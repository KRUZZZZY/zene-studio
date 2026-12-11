FIXED

## Verdict
REAL. `controller.script_start` rejected any non-absolute `path` before the loader ever saw it, so the
owner's sweep input `data/scripts/controller-surface.lua` could never start a script.

## Evidence (verified in this session)
- `src/core/ControlCommandsControllerScripts.cpp:50-52` (before): `if (!QFileInfo(path).isAbsolute())`
  returned `InvalidArgs "'path' must be an absolute file path"`, before `ControllerScript::start` at line 57.
- `src/core/ControllerScript.cpp:233-237`: `load()` opens `m_options.path` directly, so a CWD-relative
  path already resolves; `state()` at `ControllerScript.cpp:421` reports `m_options.path` verbatim.
- `src/core/ControlCommandsScript.cpp:287`: sibling `script.run` accepts any existing path, relative included.
- `tests/src/core/ControllerScriptTest.cpp:193-195` (before): asserted the refusal of `idle.lua`.

## Fix
`scriptStart` (`src/core/ControlCommandsControllerScripts.cpp:47-60`): an empty path stays `InvalidArgs`
(`"'path' must not be empty"`); a relative path is resolved with `QFileInfo(path).absoluteFilePath()`
(entry working directory) and the resolved path is stored, keeping Script State stable. Description at
line 117 updated to "a .lua file - absolute or relative to the entry working directory". Resolution base
chosen: CWD-relative, matching `script.run`'s precedent; no dataDir/search-path fallback, which would
double `data/` for the literal `data/scripts/...` input. `ControllerScript::start/load` unchanged.
`controller.script_start` stays refused for scripts (`src/core/ScriptCommandBridge.cpp:86`) and the
path-like-argument refusal (`ControllerScript.cpp:444`) is untouched. The identical refusal in
`track.preset_save` (`ControlCommandsTrackPresets.cpp:65`, write semantics) is a different command and
was not touched. Sibling files kept consistent: `docs/050-features/Q050-081.md:42` acceptance row,
`tools/mcp-zene-control/zene_control/commands_snapshot.json` description (id set and surface hash
unchanged: 940 ids, `ids_sha256 a6ac71a5...`), `tests/upstream-modifications.txt` entries.

## Regression tests
- `tests/src/core/ControllerScriptTest.cpp` `theCommandsStartReadAndStopAScript`: writes `idle.lua` to a
  `QTemporaryDir`, `QDir::setCurrent()` there, invokes `controller.script_start` with relative `idle.lua`
  and blank ports: asserts success, resolved absolute path in the result, `ControllerScript::find("a")`
  non-null, then stop. Also asserts empty path `InvalidArgs` and a missing relative file `Refused`
  ("cannot read"). Absolute-path start/read/stop unchanged.
- `tests/src/gui/ControllerMappingEditorTest.cpp` `theScriptMenuStartsReadsAndStopsAScript`: drives
  Customise > Controller Scripts > Start Script... with a relative `menu.lua` from a temp CWD, then
  Script State / Stop Script... through the real menus.
Deterministic: no sleeps, no timing, no realtime-thread effects (the command is `not_mutating` device
state; the file is read once at start on the caller thread).

## Commands run (logs in .../gui-1211-session-start-a-controller-script-bound--3aa183147ae4.r1/logs)
- `cmake --build build --target ControllerScriptTest` (RED build) > build-red1.log, EXIT=0
- `ctest -R ControllerScriptTest --output-on-failure` from build/tests > test-red1.log, EXIT=8
  FAIL: `'relative.ok' returned FALSE. ('path' must be an absolute file path)` at ControllerScriptTest.cpp:201
- `cmake --build build --target ControllerScriptTest ControllerMappingEditorTest zene` > build-green1.log, EXIT=0
- `ctest -R 'ControllerScriptTest|ControllerMappingEditorTest' --output-on-failure` > test-green1.log, EXIT=0 (2 passed)
- 4b proof: `git diff -- src/core/ControlCommandsControllerScripts.cpp > .../logs/fix.patch` then
  `git apply -R .../fix.patch`, EXIT=0; rebuild > build-red2.log EXIT=0; `ctest -R ControllerScriptTest`
  > test-red2.log EXIT=8 (FAIL without the fix); `git apply .../fix.patch` EXIT=0; rebuild > build-green2.log
  EXIT=0; `ctest -R 'ControllerScriptTest|ControllerMappingEditorTest'` > test-green2.log EXIT=0 (2 passed).
- Snapshot: launched built `zene` offscreen via `tests/control_socket_harness.py`, captured
  `control.commands_list` (940 commands) > snapshot-capture.log EXIT=0; regenerated via
  `tools/mcp-zene-control/snapshot_commands.py --from-file` > snapshot-regen.log EXIT=0. The full
  regeneration also carried 15 unrelated stale entries (vca.*, comp.select_group, control.history_jump,
  window.appearance, window.note_editor_set), so the committed snapshot was restored and only the
  `controller.script_start` description was updated to the live text; verified by JSON diff: id set
  identical, only `controller.script_start` changed, surface hash unchanged.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > feature-check.log, EXIT=0
  (6 changed files; all gates PASS: fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length).

## Self-check
- No new control commands added; ids unchanged (940-command snapshot id set identical, surface hash equal).
- No realtime-thread, undo, or project-format impact: `controller.script_start` is `not_mutating`
  (`ControlCommandsControllerScripts.cpp:99-100`); the file is read once at start on the caller thread;
  scripts are not saved with the project. No header changed.
- Registration: no new product file; changed inherited files listed in `tests/upstream-modifications.txt`
  (same commit, trailing newline preserved); `fork-sources.txt`/`all-sources.txt` untouched (no filename
  set change); feature_check PASS confirms.
- No skip added to any test; CCN and file-length gates PASS with no new items.
- Old behaviour preserved for absolute paths; empty path and missing file keep typed refusals.
- TSan not run (not available on this box, per AGENTS.md); the change is a pure string resolution at the
  command boundary, no shared state.
- Regression RED/GREEN exit codes: without the product change `ctest -R ControllerScriptTest` EXIT=8
  (test-red1.log initial, test-red2.log after `git apply -R` of fix.patch); with it EXIT=0
  (test-green1.log, test-green2.log). Deterministic: the seam is `QTemporaryDir` + `QDir::setCurrent`;
  no sleeps, timestamps, or races.
- Siblings in the changed file, untouched and consistent: `controller.script_stop` / `script_state`
  (name-only, no path semantics; `script_state` reports the stored resolved path verbatim);
  `controller.feedback`, `controller.map`, `controller.soft_takeover`, `controller.surface_state`,
  `controller.template_apply/delete/list/save`, `controller.unmap` are other commands in other files
  (`ControlCommandsController*.cpp`), none resolving a script path; the only other path into
  `ControllerScript::start` is the existing C++ test helper with absolute paths, unchanged.
- `submit_check.py` (submit-check.log): PASS, EXIT=0; the ASK items above are answered here with the
  named logs.

## Other findings
- The committed `commands_snapshot.json` is stale in 15 entries unrelated to this fix
  (`comp.select_group`, `control.history_jump`, `vca.*` result schemas, `window.appearance`,
  `window.note_editor_set`) - pre-existing on this base; a full regeneration was deliberately not
  committed here to keep this change to the one bug.
