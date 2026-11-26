FALSE-POSITIVE

# Cluster new-p8-1: applying a controller template leaves the project modified, not clean

## The finding

`src/core/ControlCommandsControllerTemplates.cpp:246` applies a template through
`ControllerSurface::applyTemplate()` and the handler never calls `setModified()`
itself, so - the finding says - "if `applyTemplate()` does not do this
internally, saving or quitting can lose the new bindings without a dirty-project
warning".

## Verdict: it does do this internally, twice over

1. The call at `src/core/ControlCommandsControllerTemplates.cpp:246` is the one
   implementation everything reaches - the command itself, the
   controller-template menu (which triggers the command,
   `src/gui/ControllerTemplateMenu.cpp:168`) and the tests - and it marks the
   project itself: `ControllerSurface::applyTemplate`
   (`src/core/ControllerSurface.cpp:165`) ends with

   ```
   205    if (created > 0 && Engine::getSong() != nullptr)
   206    {
   207        Engine::getSong()->setModified();
   208    }
   ```

   which is exactly what the command's description promises
   (`src/core/ControlCommandsControllerTemplates.cpp:217-218`: "This creates
   project state (the model's <connection> element), so the project is marked
   modified").

2. Independently of that line, the binding a template creates cannot leave the
   project clean either: `bindMidiController()` (`src/core/MidiLearn.cpp:277`)
   constructs a `MidiController`, whose `MidiPort` constructor ends with
   `updateMidiPortMode()` (`src/core/midi/MidiPort.cpp:126`), and that function
   marks the Song modified (`src/core/midi/MidiPort.cpp:488-491`). Measured, not
   assumed: with the marking at `ControllerSurface.cpp:205-208` removed, the new
   contract case still passes (`test-4.log`, exit 0).

3. The flag is the one the quit/save prompts read: `Song::isModified()` returns
   `m_modified` (`include/Song.h:552-555`), set by `Song::setModified(bool)`
   (`src/core/Song.cpp:1019-1021`). Nothing in the command path clears it: the
   journal marks the project only on undo/redo/restore
   (`src/core/ProjectJournal.cpp:173`, `:225`), and `ControlRegistry` never
   touches the flag (`src/core/ControlRegistry.cpp:441-534`, `runHandler`).

4. The sibling path is consistent: MIDI learn marks the same way, with the same
   reasoning (`src/core/MidiLearn.cpp:334-335`), as do `controller.map` and
   `controller.unmap` (`src/core/ControlCommandsControllerMap.cpp:190`, `:206`).

5. This was never different on this branch: `git blame -L 205,208` puts the
   marking in `cbb7176600`, the controller-surface lane's first commit
   (`logs/blame-1.log`). There is no earlier revision of `applyTemplate()` to be
   "already fixed" from.

No product file was changed: the commit that carries this report touches
`tests/src/core/ControllerSurfaceTest.cpp` and `docs/qwen-fixes-2026-10/cluster-new-p8-1.md`
only (`git show --stat`), and the working tree was clean when the session ended.

## What I did change, and why it is not a RED/GREEN regression test

`tests/src/core/ControllerSurfaceTest.cpp` gains two contract cases (and a
private working directory for them - see below):

- `ApplyingATemplateMarksTheProjectModified` - a clean project
  (`Song::noteProjectSaved`, the product's own post-save path), one bound
  control, a saved template, then the REAL command
  (`ControlRegistry::instance()->invoke("controller.template_apply", ...)`): the
  reply binds at least one control and `Song::isModified()` is true. This is also
  the reconfiguration path - the template re-binds the control that was already
  bound when it was saved.
- `ATemplateThatBindsNothingLeavesTheProjectClean` - a template whose only target
  does not resolve in this project (`bound` 0, `skipped` 1) leaves a clean
  project clean. This is the half that would catch the naive repair this finding
  invites (an unconditional `setModified()` in the handler).

They pin the contract the finding calls broken; they are not RED/GREEN
regression tests, because there is no defect to fix and no product change to
revert. I ran the closest honest equivalent instead: I removed the marking the
finding says is missing and the case still passed (item 2 above), which shows the
contract has two independent guarantees rather than one fragile line.

## Test matrix for this area

| Path | Case | Result |
|---|---|---|
| normal: template binds a resolvable control | `ApplyingATemplateMarksTheProjectModified` | PASS (`test-5.log`) |
| reconfiguration: the same control is already bound | same case (the apply re-binds) | PASS (`test-5.log`) |
| skip/failure: no target resolves | `ATemplateThatBindsNothingLeavesTheProjectClean` | PASS (`test-5.log`) |
| not found: template name does not exist | `TemplatesReportWhatTheyCannotResolve` (pre-existing) | PASS (`test-6.log`) |
| exhaustion | none in this path: the store is files, not a bounded pool | n/a |
| audio thread | untouched: no product change, and the cases run on the test thread only | n/a |
| undo | untouched: the command's recorded descriptor is unchanged, no step added | n/a |
| platform | `QTemporaryDir` + `ConfigManager::setWorkingDir` (the pattern `ControlChainPresetTest` and `ControlArmReversibilityTest` already use); no POSIX-only absolute-path test | gates PASS |

The store hangs off `<Documents>/Zene Studio/presets/controller-templates/`
(`include/ConfigManager.h:121-124`, `src/core/ControllerSurface.cpp:100-107`), and
on this box `<Documents>` is a read-only mount, so the two new cases take a
working directory of their own. Without that they could not run here at all.

## Commands I ran and their exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-1.r1/logs`.

| # | Exact command | Exit | Log |
|---|---|---:|---|
| 1 | `cmake --build build --target ControllerSurfaceTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` | 0 | `build-3.log` |
| 2 | `cd build/tests && ./ControllerSurfaceTest ApplyingATemplateMarksTheProjectModified ATemplateThatBindsNothingLeavesTheProjectClean > .../logs/test-3.log 2>&1; echo EXIT=$?` | 0 | `test-3.log` (`PASS` on both) |
| 3 | remove the marking (patch kept as `no-marking.patch`): `git diff -- src/core/ControllerSurface.cpp > .../logs/no-marking.patch` | 0 | `no-marking.patch` |
| 4 | `cmake --build build --target ControllerSurfaceTest -j4 > .../logs/build-4.log 2>&1; echo BUILD_EXIT=$?` | 0 | `build-4.log` (`ControllerSurface.cpp` rebuilt) |
| 5 | `cd build/tests && ./ControllerSurfaceTest ApplyingATemplateMarksTheProjectModified > .../logs/test-4.log 2>&1; echo RED_EXIT=$?` | 0 | `test-4.log` - the case passes without the marking, which is item 2 of the verdict |
| 6 | `git apply -R .../logs/no-marking.patch; echo APPLY_R_EXIT=$?` | 0 | marking restored |
| 7 | `cmake --build build --target ControllerSurfaceTest -j4 > .../logs/build-5.log 2>&1; echo BUILD_EXIT=$?` | 0 | `build-5.log` |
| 8 | `cd build/tests && ./ControllerSurfaceTest ApplyingATemplateMarksTheProjectModified ATemplateThatBindsNothingLeavesTheProjectClean > .../logs/test-5.log 2>&1; echo GREEN_EXIT=$?` | 0 | `test-5.log` (`Totals: 4 passed, 0 failed`) |
| 9 | `cd build/tests && ctest -R ControllerSurfaceTest --output-on-failure > .../logs/test-6.log 2>&1; echo CTEST_EXIT=$?` | 8 | `test-6.log` - the 16 other cases pass; the one failure is the pre-existing `TemplatesSaveListReadAndApply` (see Other findings) |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo GATES_EXIT=$?` | 0 | `gates-1.log` - all eight rows PASS |
| 11 | `git blame -L 205,208 --date=short -- src/core/ControllerSurface.cpp > .../logs/blame-1.log 2>&1; echo BLAME_EXIT=$?` | 0 | `blame-1.log` |
| 12 | `mkdir -p "/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates"` (why the store cannot be used here) | 1 | `env-probe.log`: `Read-only file system` |

Not claimed: no full-suite run, no GUI harness run (no GUI file changed), and the
`ctest` family is not green here because of the read-only store (item 9).

## Self-check

1. *Does the regression test FAIL with the product change reverted and PASS with
   it?* There is no product change: the verdict is FALSE-POSITIVE, and the two
   cases are contract guards, not a regression pair. I ran the nearest equivalent
   (`no-marking.patch` applied, rebuilt, run: exit 0 - `test-4.log`) and it shows
   the contract is guaranteed twice: `ControllerSurface.cpp:205-208` and the
   `MidiPort` constructor's `updateMidiPortMode()` (`MidiPort.cpp:126` ->
   `:488-491`). A test that isolated one of those two lines is impossible from
   outside, and claiming one would be a fake RED.
2. *Is the test deterministic?* Yes: no wall clock, no sleep, no thread. The seams
   are `ConfigManager::setWorkingDir()` onto a `QTemporaryDir` (restored by a
   `qScopeGuard` on every return path) and `Song::noteProjectSaved(QString())`
   for a known-clean project; the binding is injected through the landed MIDI
   learn path with an explicit channel/controller.
3. *Is the fix at the cause and complete, all callers and siblings checked?*
   There is no fix to make. `ControllerSurface::applyTemplate` has exactly one
   product caller (`ControlCommandsControllerTemplates.cpp:246`); its siblings
   are consistent (`MidiLearn.cpp:329-335`, `ControlCommandsControllerMap.cpp:187`,
   `:199`); and the wider type the value flows into is the `MidiPort`, which marks
   the project on its own (`MidiPort.cpp:488-491`).
4. *No collateral damage?* No product file changed, so old projects, saved data
   and every other caller behave byte-identically. The new cases write only inside
   a `QTemporaryDir` and remove their template files.
5. *If ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.*
   `src/core/ControllerSurface.cpp:205-208` (the marking the finding says is
   missing), `src/core/ControlCommandsControllerTemplates.cpp:246` (the call that
   reaches it), `src/core/midi/MidiPort.cpp:126` with `:488-491` (the second,
   independent marking), `include/Song.h:552-555` (the flag read by the quit
   prompt), `blame-1.log` (the marking predates the feature commit).
6. *Sibling commands in the command files I changed:* none changed - the diff
   touches `tests/src/core/ControllerSurfaceTest.cpp` and this report only.

## Other findings

- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` (pre-existing, line 496)
  fails **in this sandbox only**: it writes into the real template store under
  `<Documents>/Zene Studio/`, and `<Documents>` is a read-only mount here
  (`env-probe.log`, `MKDIR_EXIT=1`). It fails at HEAD, on a case this change does
  not touch, and every other case in the file passes (`test-6.log`). Not repaired
  here: making that case hermetic would change an existing test outside this
  finding's scope.
- Applying a template marks the project twice (the surface's explicit call and
  the `MidiPort` constructor). Harmless and not changed; recorded because it is
  the reason a handler-only reading of this command is misleading.
- The test log prints `JO-ID ... already in use by Midicontroller!` twice, from
  cases that existed before this change (`test-6.log`). Not investigated here.
