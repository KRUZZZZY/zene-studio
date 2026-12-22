FIXED

# Cluster new-p20-32-port: saving over or deleting a controller template has no inverse

## Verdict: REAL

`ControllerSurface::saveTemplate()` (`src/core/ControllerSurface.cpp:115-136`) replaces a template file with a
`QSaveFile`; `ControllerSurface::removeTemplate()` (`src/core/ControllerSurface.cpp:212-215`) is a bare
`QFile::remove`. Neither kept the previous file state, and the two command handlers recorded no file undo step.

On the target tree the save handler described an irreversible `controller.template_delete` inverse
(`ControlCommandsControllerTemplates.cpp` pre-fix, now replaced at `:216-240`), and delete described an
irreversible file deletion (`:382-402`, pre-fix payload). The reversibility rows were `snapshot`, `reversible=false`
(`src/core/ControlReversibilityTableController.cpp`, now `:107-118` and `:131-138`). `control.undo` therefore
refused "cannot undo 'controller.template_save'" and left the file changed. The RED run below measured it:
`journal->undoDepth()` was 0 after save/delete where one step was expected, and the transaction was not reversible
(`test-red-1.log`, `test-4b-red-1.log`).

The target tree already carried Luna cluster 2772's no-op-delete guard and registry rule; both are preserved:
`ControlCommandsControllerTemplates.cpp:391-402` emits a transaction only inside `if (removed)`, and
`ControlRegistry.cpp:317-345` (`snapshotReportsNoChange` / `changedNothing`) is untouched. The existing
`ControllerSurfaceTest::DeletingATemplateThatDoesNotExistRecordsNoUndoStep` passes unchanged (`test-family-2.log`).

## The fix (re-authored directly on the current train tree)

`src/core/ControlCommandsControllerTemplates.cpp`:

- `TemplateFileState`, `readTemplateFileState`, `writeTemplateFileState`, `applyTemplateFileStep`,
  `recordTemplateFileStep` and `templateTransaction` are at `:84-164`.
- Save (`:212-240`) captures the template file's prior bytes BEFORE `surface.saveTemplate(name)` (`:218-220`), then
  calls `recordTemplateFileStep(path, previous, previousKnown)` (`:228`). That helper compares the before/after state
  and pushes ONE structural journal action through `addStructuralUndoStep` (`:142-151`) carrying the before/after
  bytes; the undo closure writes the old bytes back (or removes a file the save created), the redo writes the new
  state (`:129-136`). It returns true only when the file state actually changed and the step was really pushed; a
  failed write is reported through `recordActionRestoreFailure` (`:132-135`). The result's `__transaction`
  (`:236-240`) is `reversible=true` only when `recorded` is true, and says `reversible=false` when the file did
  not change, prior bytes were unreadable, or the journal is not journalling.
- Delete (`:381-402`) captures the prior bytes at `:382-385`, keeps target's `if (removed)` guard at `:397-402`,
  and computes `recorded` / emits `templateTransaction(before, recorded)` only when removal actually occurred.
  A delete of a missing name (`removed=false`) emits no transaction and records no step, preserving target's
  `snapshotReportsNoChange` (`removed:false`) path.

`src/core/ControlReversibilityTableController.cpp` (`:107-118` and `:131-138`): the `controller.template_save` and
`controller.template_delete` rows move to `snapshot` with `reversible=true`, describing the captured-file-bytes
action step. The class stays `snapshot`, so the A16 histogram is unchanged; `controller.template_apply` and the
other controller rows are untouched.

`ControllerSurface.cpp` and `include/ControllerSurface.h` are untouched, so the template file format, directory and
name rules are unchanged. No control command, result schema or description was added or changed.

## Regression test

`tests/src/core/ControllerSurfaceTemplateUndoTest.cpp` (registered in `tests/CMakeLists.txt:397-399`,
`tests/fork-sources.txt` and `tests/all-sources.txt`). It drives the real `controller.template_save` /
`controller.template_delete` through the registry, then `control.undo` / `control.redo`, against a `QTemporaryDir`
working directory and compares the file byte for byte. No sleep, wall clock, thread or randomness is used.

| Case | What it proves |
|---|---|
| `undoOfASaveOverATemplateRestoresTheOldFile` | normal overwrite: one step, reversible snapshot record, undo restores old bytes, redo restores saved bytes |
| `undoOfADeleteRestoresTheDeletedFile` | normal delete: one step, reversible snapshot record, undo restores bytes, redo removes again |
| `undoOfAFirstSaveRemovesTheNewFile` | save with no prior file: undo removes the created file, redo rewrites it |
| `savingUnchangedBytesRecordsNoNewStep` | reconfiguration/no-op path: saving identical bytes adds no step and reports not-reversible |
| `deletingAMissingTemplateLeavesTheUndoStackAlone` | failure/no-op + target 2772 path: no transaction, no step, previous save still undoes in one step |
| `eachCommandAddsExactlyOneStep` | save and delete each add exactly one recorded reversible step |

Test matrix beyond the automated cases: a failed save returns before `recordTemplateFileStep` (no step; file write
is atomic via `QSaveFile` in `ControllerSurface.cpp:129-135`); an unreadable previous file makes
`readTemplateFileState` return false and records no inverse; a non-journalling journal makes
`addStructuralUndoStep` return false and `recorded=false`; the undo byte budget is charged the measured
before+after bytes (`:146`); an undo/redo write failure is recorded through `recordActionRestoreFailure` (`:132`)
so `control.undo`/`control.redo` refuse typed (needs a failing disk, not automated). Audio thread: none of this
runs per period; all code is in command handlers and journal closures on the control thread (no new locks, waits,
signals or audio-path allocation). Platform: only Qt 5/6 `QFile`, `QDir`, `QFileInfo`, `QSaveFile` APIs are used;
no POSIX-only path assumptions.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-32-port.r3/logs`.

- RED (test added, product change absent):
  - `cmake --build build --target ControllerSurfaceTemplateUndoTest -j4 > build-red-1.log 2>&1` EXIT=2 (new test needed CMake reconfigure)
  - `cmake --build build --target rebuild_cache -j4 > build-cache-1.log 2>&1` EXIT=0
  - `cmake --build build --target ControllerSurfaceTemplateUndoTest -j4 > build-red-2.log 2>&1` EXIT=0
  - `cd build/tests && ctest -R '^ControllerSurfaceTemplateUndoTest$' --output-on-failure > test-red-1.log 2>&1` **EXIT=8** (5 failed, 3 passed)
- GREEN:
  - `cmake --build build --target zene ControllerSurfaceTemplateUndoTest ControllerSurfaceTest ReversibilityContractTest ControlSurfaceReferenceTest ControlSuccessPathsTest -j4 > build-green-1.log 2>&1` EXIT=0
  - `cd build/tests && ctest -R '^ControllerSurfaceTemplateUndoTest$' --output-on-failure > test-green-1.log 2>&1` **EXIT=0**
  - `ctest -R '^(ControllerSurfaceTest|ControllerSurfaceTemplateUndoTest|ReversibilityContractTest|ControlSurfaceReferenceTest|ControlSuccessPathsTest)$' --output-on-failure > test-family-1.log 2>&1` EXIT=8 — only the pre-existing HOME-path failures `ControllerSurfaceTest::TemplatesSaveListReadAndApply` and `ControlSuccessPathsTest`'s file-store cases (`~/Documents` is read-only on this box); `DeletingATemplateThatDoesNotExistRecordsNoUndoStep`, `ReversibilityContractTest` and `ControllerSurfaceTemplateUndoTest` pass.
  - `cmake --build build --target ControllerSurfaceTemplateUndoTest ControllerSurfaceTest ControlSuccessPathsTest ReversibilityContractTest ReversibilityUndoTest ControlRegistryTest ControlRegistryNestingTest ControlSurfaceReferenceTest UndoHonestyTest ScriptMemoryBudgetTest ControlResultSchemaTest -j4 > build-family-1.log 2>&1` EXIT=0
  - `HOME=<run>/tmp/scratch-home ctest -R '^(ControllerSurfaceTemplateUndoTest|ControllerSurfaceTest|ControlSuccessPathsTest|ReversibilityContractTest|ReversibilityUndoTest|ControlRegistryTest|ControlRegistryNestingTest|ControlSurfaceReferenceTest|UndoHonestyTest|ScriptMemoryBudgetTest|ControlResultSchemaTest)$' --output-on-failure > test-family-2.log 2>&1` **EXIT=0** (11/11 passed)
- Step 4b (formal revert/reapply):
  - `git diff -- src/core/ControlCommandsControllerTemplates.cpp src/core/ControlReversibilityTableController.cpp > fix.patch` EXIT=0
  - `git apply -R fix.patch > 4b-revert-1.log 2>&1` EXIT=0; `cmake --build build --target zene ControllerSurfaceTemplateUndoTest -j4 > build-4b-red-1.log 2>&1` EXIT=0; `ctest -R '^ControllerSurfaceTemplateUndoTest$' --output-on-failure > test-4b-red-1.log 2>&1` **EXIT=8**
  - `git apply fix.patch > 4b-reapply-1.log 2>&1` EXIT=0; `cmake --build build --target zene ControllerSurfaceTemplateUndoTest -j4 > build-4b-green-1.log 2>&1` EXIT=0; `ctest -R '^ControllerSurfaceTemplateUndoTest$' --output-on-failure > test-4b-green-1.log 2>&1` **EXIT=0**
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-32-port > gates-1.log 2>&1` **EXIT=0**: eight PASS rows (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`), `RESULT: PASS`.

## Self-check

- Regression test fails with product change reverted and passes restored: yes. Reverted `test-4b-red-1.log` EXIT=8; restored `test-4b-green-1.log` EXIT=0. The initial test-only RED is `test-red-1.log` EXIT=8.
- Deterministic: yes. No sleeps, wall clock, threads or randomness. Seam: `QTemporaryDir` working directory set through `ConfigManager::setWorkingDir`, fixed old file bytes, `ProjectJournal::undoDepth()`, and `control.transactions` count; all commands run synchronously.
- Fix at cause and complete, callers/siblings checked: `saveTemplate`/`removeTemplate` callers in `src/` are only the two handlers fixed here (`ControlCommandsControllerTemplates.cpp:222,385`) plus tests; `ControllerSurface.cpp` implementation is unchanged. `controller.template_list` (non-mutating), `controller.template_apply` (snapshot false; project-connection state, not this file-undo finding), `controller.surface_state`, `controller.soft_takeover`, `controller.feedback`, `controller.map`/`unmap` and `controller.script_*` are unchanged and do not use the new file transaction helper. No caller is left inconsistent.
- No collateral damage: file format/path/name rules unchanged (`ControllerSurface.cpp` untouched), old templates load exactly as before; no new limit/check added; command schemas/descriptions unchanged (commands snapshot/canary untouched); A16 class stays `snapshot` and `ReversibilityContractTest` passes in `test-family-2.log`. Target's `ControlRegistry::snapshotReportsNoChange` semantics (`ControlRegistry.cpp:317-345`) and existing `ControllerSurfaceTest::DeletingATemplateThatDoesNotExistRecordsNoUndoStep` pass.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable; verdict is FIXED.

Sibling commands listed for the changed command files (`controller.*` group): `surface_state`, `soft_takeover`,
`feedback`, `template_save`, `template_list`, `template_apply`, `template_delete`, and the other controller verbs
living in `ControlCommandsController.cpp` / `ControlCommandsControllerMap.cpp` /
`ControlCommandsControllerScripts.cpp`: none of the other files were changed and none reply with a false
`removed`/changed boolean into the new logic. `template_save` and `template_delete` are the fixed pair;
`template_list` and `surface_state` are reads; `template_apply`, `soft_takeover`, `feedback`, `map`, `unmap`,
`script_start`, `script_stop`, `script_state` keep their existing classes and handlers.

## Other findings

- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` and the file-store cases of `ControlSuccessPathsTest` fail under the default sandbox HOME because `~/Documents` is read-only; they pass with a writable temporary HOME (`test-family-2.log`). Pre-existing, not touched here.
- `controller.template_apply` still records an irreversible transaction when it binds nothing (`bound=0`), the same no-op shape noted in `cluster-2772.md`; it is outside this save/delete finding and was not changed.
