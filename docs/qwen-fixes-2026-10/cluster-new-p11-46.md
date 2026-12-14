FIXED

# cluster new-p11-46 — Empty batch conversion reports success without queuing work

Verdict: REAL, fixed at the cause in the convert pre-check. Regression test
`ProjectToolsTest::anEmptyConversionIsRefused` fails with the product change reverted (ctest EXIT 8) and passes
with it (EXIT 0).

## What was wrong (evidence on this branch, before the fix)

- `render.convert` takes `files` as an array and `out_dir` as a string, both required
  (`src/core/ControlCommandsRenderQueue.cpp:426-431`). The array schema is `arrayProperty()`
  (`src/core/ControlVocabulary.cpp:98`), which carries only `"type": "array"` — no `minItems` — and the registry's
  validation only checks the argument is present and of the declared type, so `files: []` passed validation.
- `convertTargets()` (`src/core/ControlCommandsRenderQueue.cpp:190` at base `34b5e30a24`, `:191` after the fix) only
  walked the array:
  `for (const QJsonValue& value : files) { ... }` then `return true`. With an empty array the loop body never ran,
  nothing failed, and `targets` came back empty.
- `convertFiles()` (`:216` at base, `:223` after) then did: `convertTargets(...)` returned true, the capacity check
  `queue().jobs().size() + 0 > RenderQueue::MaxJobs` was false, the queue loop `for (const auto& [source, out] : targets)`
  queued nothing, and the handler ended at `return ControlResult::success({{QStringLiteral("jobs"), jobs}});` (`:242` at
  base, `:249` after) with `ok = true` and `jobs: []`.
- The patrol's line numbers had moved (`143-167,182-195`; the pre-check was at 190 and the handler at 216 in the base
  commit). The described behaviour was real: a caller was told a batch conversion had been queued and the queue was
  untouched.

## Fix

`src/core/ControlCommandsRenderQueue.cpp:194-199` — the empty list is refused first, in the function that does every
other check on that list, before anything is queued:

```cpp
	if (files.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'files' is empty: a batch conversion needs at least one file to convert"));
		return false;
	}
```

The doc comment above `convertTargets` now names the empty list as one of its refusals. Nothing else changed:

- one caller: `convertTargets` is called once, from `convertFiles` at `:238` (`grep`-counted in the file: 1 call site);
  the refusal travels back as that call's `ControlResult error`, the same path as its missing-source and
  overwrite refusals.
- `ControlErrorKind::InvalidArgs` is the kind its sibling refusals in the same function already use (`out_dir` not
  absolute, `bit_depth` not 16/24/32), so a client sees the same error class as for any other malformed argument.
- no header changed, no command added, no args schema changed: `tools/mcp-zene-control/zene_control/commands_snapshot.json`
  and the reversibility table (`render.convert` stays `NotMutating`, `src/core/ControlReversibilityTableW3Library.cpp:90`)
  are untouched. Nothing on the audio thread; the handler runs on the control thread (`ControlRegistry::invoke`).
- non-empty lists are unaffected: the refusal only fires on `files.isEmpty()`, and
  `ProjectToolsTest::aConversionOfTwoFilesQueuesBoth` (new) drives two files through the same command and both jobs
  reach `done`.

## Regression test

`tests/src/core/ProjectToolsTest.cpp` (the existing file for this area; already in `tests/fork-sources.txt`):

- `anEmptyConversionIsRefused` (`:225`) — calls `render.convert` with `files: []` and an absolute `out_dir` and asserts
  `ok == false`, `errorKind == InvalidArgs`, a non-empty message, and that the queue list's `jobs` count and
  `capacity_refusals` are unchanged (the empty list must not be answered as a full queue).
- `aConversionOfTwoFilesQueuesBoth` (`:239`) — the guard against an over-broad refusal: two real files are still
  queued and both jobs reach `done`. It passes before and after the fix by design; the regression is the slot above.

Determinism: no wall-clock reads, sleeps, threads or ordering races. The assertions ride on the command result and
the queue's own `render.queue_list` payload; the second slot waits on the queue's state through `QTRY_COMPARE`
(the pattern the file already uses), not on a timer.

## Commands I ran, with their EXIT codes

RED (test added, product code untouched) — log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-46.r1/logs`:

| step | command | log | EXIT |
|---|---|---|---|
| build | `cmake --build build --target ProjectToolsTest -j4` | `build-1.log` | 0 |
| test | `cd build/tests && ctest -R "^ProjectToolsTest$" --output-on-failure` | `test-1-red.log` | **8** |

RED detail (`test-1-red.log:11`):

```
FAIL!  : ProjectToolsTest::anEmptyConversionIsRefused() '!refused.ok' returned FALSE. (an empty 'files' list was accepted as a batch conversion)
   Loc: [../../tests/src/core/ProjectToolsTest.cpp(230)]
```

GREEN (fix applied):

| step | command | log | EXIT |
|---|---|---|---|
| build | `cmake --build build --target zene ProjectToolsTest -j4` | `build-2.log` | 0 |
| test | `cd build/tests && ctest -R "^ProjectToolsTest$" --output-on-failure` | `test-2-green.log` | 0 |

Step 4b — the test catches the bug (product file reversed, not the test):

| step | command | EXIT |
|---|---|---|
| patch out | `git diff -- src/core/ControlCommandsRenderQueue.cpp > .../logs/fix.patch` | 0 |
| revert | `git apply -R .../logs/fix.patch` | 0 |
| build | `cmake --build build --target zene ProjectToolsTest ControlSuccessPathsTest -j4` (`build-4-reverted.log`) | 0 |
| test | `cd build/tests && ctest -R "^(ProjectToolsTest\|ControlSuccessPathsTest)$" --output-on-failure` (`test-5-red-proved.log`) | **8** |
| restore | `git apply .../logs/fix.patch` | 0 |
| build | `cmake --build build --target zene ProjectToolsTest -j4` (`build-5-restored.log`, `BUILD_EXIT=0`) | 0 |
| test | `cd build/tests && ctest -R "^ProjectToolsTest$" --output-on-failure` (`test-6-green-restored.log`) | 0 |

The reverted run fails exactly the new slot (`test-5-red-proved.log`, `ProjectToolsTest.cpp(230)`) and passes all other
`ProjectToolsTest` slots.

Family (`ctest -R`, built first with `build-3-family.log` EXIT 0):

| step | command | log | EXIT |
|---|---|---|---|
| family | `ctest -R "^(ProjectToolsTest\|ControlRenderJobTest\|ControlRenderOutputPathTest\|RenderJobQueueTest\|RenderQueueFreezeRefusalTest\|RenderSourceGuardTest\|ControlBounceRenderTest\|RenderTaskLifecycleTest\|ScriptCommandBridgeTest\|ControlSuccessPathsTest)$" --output-on-failure` | `test-7-family-fixed.log` | 8 (9/10; see Other findings) |
| family minus the environment-bound test | same command without `ControlSuccessPathsTest` | `test-8-family-without-env-failure.log` | 0 (9/9) |

## Gates — `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log`, EXIT 0, unpiped)

```
feature-check kads-new-p11-46 (base 34b5e30a2, 3 changed files; logs in .../build/feature-check)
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

The same table re-run on the committed tree (4 changed files, `gates-2-final-tree.log`, `GATES2_EXIT=0`): every row
PASS, `RESULT: PASS`. `submit_check.py` on that tree (`submit-2.log`, `SUBMIT2_EXIT=0`): 5 PASS, 0 FAIL,
`RESULT: PASS - submit`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R .../fix.patch`
  (EXIT 0), rebuild (EXIT 0), `ctest -R "^ProjectToolsTest$"` → EXIT 8 with
  `anEmptyConversionIsRefused ... '!refused.ok' returned FALSE` (`test-5-red-proved.log`, `ProjectToolsTest.cpp(230)`);
  `git apply .../fix.patch` (EXIT 0), rebuild (EXIT 0), same ctest → EXIT 0 (`test-6-green-restored.log`).
- **The test is deterministic.** No timing, sleeps or threads: it asserts on the command's `ControlResult`
  (`ok`, `errorKind`, `errorMessage`) and on two `render.queue_list` payloads taken before and after the call in the
  same slot. The second slot waits for a job state with `QTRY_COMPARE` on the queue's own state, as the file's
  existing conversion slots do; no new timestamp or seam was needed.
- **The fix is at the cause and complete.** One caller of `convertTargets` (`convertFiles:238`); the refusal flows
  through that call's existing `ControlResult error`. Every entry point into `render.convert` reaches the same handler:
  the registry (`ControlCommandsRenderQueue.cpp:426`), `zene.command()` from Lua (`ScriptCommandBridge.cpp:100`, which
  only maps path-like args and passes the table through), and the GUI command `Convert Files...`
  (`src/gui/CommandLists.cpp:360`). Sibling commands in this file — `render.queue_add` (single `out`, no list),
  `render.queue_list`, `render.queue_cancel`, `render.queue_clear`, `render.queue_report`, `app.tasks`,
  `app.task_cancel`, `render.queue_bounce` — take no file list and are untouched; `render.convert` is the only command
  in the surface whose argument is an array of paths (`ScriptCommandBridge::commandPathArgs`).
- **No collateral damage.** No serializer, project format or save path changed, so old projects load as before (the
  whole `ProjectToolsTest` still passes, including its project-alternative and clipboard slots). The new check can only
  fire on an empty array: a one-file list (`aConversionEndsWithAReport`) and a two-file list
  (`aConversionOfTwoFilesQueuesBoth`) are still queued, and the capacity refusal for large batches is unchanged and
  still tested by its own slot path.
- **Realtime, undo, commands.** No audio-thread code (`processImpl`/`play`/`AudioEngine`) is touched; the handler runs
  on the control thread. No undo step is added or changed — `render.convert` remains `NotMutating`
  (`src/core/ControlReversibilityTableW3Library.cpp:90`). No control command, args schema or reversibility entry was
  added: `git diff --name-only 34b5e30a24..HEAD` lists only `src/core/ControlCommandsRenderQueue.cpp`,
  `tests/src/core/ProjectToolsTest.cpp`, `tests/upstream-modifications.txt` and this report - no command registration,
  no `commands_snapshot.json`, no reversibility table.

- **Sibling commands the changed file mentions (`app.*`, `mastering.*`).** `submit_check.py` lists `app.about`,
  `app.ask`, `app.help`, `app.online_help`, `app.tasks`, `app.task_cancel`, `app.tour`, `app.tours`,
  `app.update_check_get`, `app.update_check_run`, `app.update_check_set`, `app.version`, `app.whats_new`,
  `mastering.get_state`, `mastering.list_candidates` — it groups by the command group named in the changed file, and
  this file registers `app.tasks`/`app.task_cancel` and *reads* `mastering.get_state` (`:373`) for the task list.
  None of them takes a file list: the `app.*` handlers are registered under `src/gui/ControlCommandsShell.cpp`
  (`app.about` at `:166`) and `src/gui/MainWindow.cpp:553`, and `mastering.*` is registered in the mastering commands;
  this file only invokes `mastering.get_state` and lists tasks. The changed function `convertTargets` is static to
  `render.convert`, so none of them is affected or needs a matching change.
- **Verdict is not ALREADY-FIXED/FALSE-POSITIVE**, so that ASK has no answer beyond this note: the behaviour was
  reproduced on this branch (RED run above) and the code that produced it is cited by file:line under "What was wrong".

## Other findings

- `ControlSuccessPathsTest` fails three slots in this session (`controllerFeedbackTakeoverAndTemplates`,
  `failedBuiltInDocumentKeepsCurrentSession`, `failedBuiltInDocumentSaveKeepsCurrentSession`) because they write under
  `~/Documents/Zene Studio/...`, which is a read-only mount here: `mkdir -p '/home/kruzzzzy/Documents/Zene Studio/presets'`
  → `mkdir: cannot create directory ...: Read-only file system` (EXIT 1). Not caused by this fix: the same three fail
  identically with the product change reverted (`test-5-red-proved.log`) and with it applied
  (`test-7-family-fixed.log`). Left alone; no test was weakened or skipped.
