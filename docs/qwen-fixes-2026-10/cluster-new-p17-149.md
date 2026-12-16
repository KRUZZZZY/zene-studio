FALSE-POSITIVE

# Cluster new-p17-149: "Preset render reports the acknowledgement, not the render result"

Finding (`BUG 11`, `src/gui/RenderPresetMenu.cpp:129`, confidence low): the `Render Song with
Preset...` action "reports only the immediate result of `render.render`"; *if* that command answered
with an acknowledgement, a render that fails later would never be shown by this action. Proposed fix:
"Listen for the asynchronous completion and report its final result."

## Verdict

Not a product defect. `render.render` has no asynchronous acknowledgement: its handler blocks on the
render child process, and the `ControlResult` it returns **is** the render's own final result - success
with the file's `path`/`bytes`/`sha256`, or a typed `refused` carrying the child's own closing words.
The menu reports exactly that value (`report()`), so a render that fails after the command accepted
the request **is** shown by this action. The finding is explicitly conditional ("If that command
follows the asynchronous acknowledgement pattern"); the condition does not hold, and that pattern was
considered and rejected for this command family because a deferred reply would break every agent that
consumes the synchronous result.

## Code evidence (file:line, all read in this session)

The menu side - the value reported is the invoke's own return value:

- `src/gui/RenderPresetMenu.cpp:124-133` - `renderWithPreset()`: `const ControlResult rendered =
  ControlRegistry::instance()->invoke("render.render", {{"out", out}});` (`:129-130`), then
  `report("render.render", rendered);` (`:132`). There is nothing "immediate" it could be reporting
  instead: `invoke` does not return until the render has finished (see below).
- `src/gui/RenderPresetMenu.cpp:97-103` - `report()`: `if (result.ok) { return; }` then
  `QMessageBox::warning(...)` with `result.errorMessage` (`:102`), or a `qWarning` line when the
  instance is unattended (`:101`). A failed render therefore surfaces through this action.
- `src/gui/RenderRangeMenu.cpp:103-109` - the sibling route to the same command (Navigate > Range >
  Render Selection...): same shape, `invoke("render.render", ...)` then `report(title, rendered)`.

The command side - `render.render` replies only when the render is over:

- `src/core/ControlRegistry.cpp:238` - `invoke()` is `dispatch(id, args, false)`; `:274-288` runs the
  handler on the UI thread (`runOnUiThread`, `:219-235`) and returns its `ControlResult`. There is no completion
  callback, job id or reply sink anywhere in the type (`include/ControlRegistry.h:70-79`: `ControlResult`
  holds only `ok`, `result`, `errorKind`, `errorMessage`).
- `src/core/ControlCommandsProject.cpp:564` - `cmd.handler = [](const QJsonObject& args) { return
  renderSession(args); };` - the only registration of `render.render`: `cmd.id` is set once, at `:518`,
  inside `registerRenderRender` (`:515`), whose only caller is `registerProjectCommands` (`:611`), and
  a search for `registerRenderRender` returns that one definition and that one call.
- `src/core/ControlCommandsProject.cpp:468-469` - `renderSession` calls `runCliRender(...)` and takes
  its result; `:416-422` - the child is started and then **waited for**:
  `renderer.waitForStarted(30000) && renderer.waitForFinished(renderTimeoutMs())`.
- `src/core/ControlCommandsProject.cpp:472-477` - when the child did not finish, exited non-zero,
  wrote no file or wrote an empty one, the command returns
  `ControlResult::failure(ControlErrorKind::Refused, renderFailureMessage(exitCode, diagnostics))`.
  `:364-371` builds that message from the child's own stderr tail; `:479-512` builds the success
  result (`path`, `bytes`, `sha256`, `frames`).
- The command's own published contract, `tools/mcp-zene-control/zene_control/commands_snapshot.json:27941`
  (the live snapshot the `ControlCommandsSnapshot` ctest holds equal to the binary): "Runs in a CHILD
  process, so the declared bound applies: this surface does not answer - not even `control.ping` -
  until it finishes". No ack, so nothing to "listen for".

The intended contract, written down before this run:

- `docs/m0-design/render-jobs.md:88-90` ("Legacy synchronous replies"): "`ControlRegistry::invoke()`
  returns `ControlResult` synchronously... neither API accepts a completion callback or retains a
  request id/reply sink. `mastering.run` is asynchronous only because it changes its reply to an ACK
  and has a poll command, which would break the legacy bounce/freeze/flatten/range result contracts...
  This limitation is explicit and unresolved until the control transport gains deferred replies."
  `mastering.run` is the one by-design async ack of this family (job brief, "By design").
- `docs/m0-design/render-jobs.md:62` ("Considered and rejected" #5): "**Replace the current command
  result with an async acknowledgement.** That would break existing agents that consume `path`,
  frame/hash data, landing ids, and undo metadata from the current synchronous reply." - the exact
  change the finding proposes for `render.render`.
- `docs/KNOWN-LIMITATIONS.md:1746-1755`: every render-running command "blocks the dispatch thread on
  `waitForFinished(600000)`... and the deferred-reply fix that document designs is **not built in this
  release**". The GUI freeze the wait implies is recorded there; the reported failure being swallowed
  is not a symptom of it.
- `src/core/ControlReversibilityTablePassive.cpp:208-216` - `render.render` is `NotMutating`: it adds no
  undo step, so the failure path cannot leave a half-recorded step either.

## Executable evidence (this session, the worktree's own `build/zene`)

1. `ControlRenderOutputPublish` (registered ctest, drives the REAL binary over `--control-socket`)
   injects a render that cannot finish (RLIMIT_FSIZE, no sleeps) and asserts, at
   `tests/control-render-output-publish.py:220-223`, "a render that cannot finish is refused, not
   reported ok" - `reply["ok"] is False and reply["error"]["kind"] == "refused"`. An ack-then-complete
   command would have answered `ok` here and the assertion would fail. It passed this session:
   `1/1 Test #1022 ... Passed 16.49 sec`, EXIT=0 (`001-ctest-ControlRenderOutputPublish.log`).
2. The full gate table: 8/8 PASS, EXIT=0 (`006-feature_check-after-commit.log`).
3. `RenderPresetMenuTest` (the menu's own Qt test, the ctest family of the file the finding names) was
   not built in this tree at first (`logs/003`, "Unable to find executable", EXIT=8); built with
   `cmake --build build --target RenderPresetMenuTest -j4` (EXIT=0, `logs/004`) it passes:
   `1/1 Test #632: RenderPresetMenuTest ... Passed 2.32 sec`, EXIT=0 (`logs/005`).

## Test matrix for the finding as written

There is no product change, so there is no red/green pair to show: a regression test for the *claimed*
bug cannot be made to fail, because the premise (an ack that the menu mistakes for success) does not
exist. What each row of the usual matrix would have to demonstrate, and what is actually there:

| Path | What the claimed bug would need | What this branch has |
|---|---|---|
| Normal path | menu renders, reports success | `invoke` returns after the child exits; `report()` returns early on `ok`; success result at `ControlCommandsProject.cpp:479-512` |
| Failure | menu shows the failure | typed `refused` in the same reply (`:472-477`), shown by `report()` (`RenderPresetMenu.cpp:100-102`); proven end-to-end by `ControlRenderOutputPublish` |
| Exhaustion | a failed render must not look like success | "a render that cannot finish is refused, not reported ok" (`control-render-output-publish.py:221-223`); zero-byte output also fails (`:473`) |
| Reconfiguration | applied preset governs the render, cancel path unchanged | `export.preset_apply` feeds `controlExportPresetRenderArgs`; `RenderPresetMenuTest::aPresetIsSavedAppliedAndDeletedFromTheMenu` covers the cancelled picker |
| Audio thread | no new allocation/lock/wait on the audio path | no code change. The wait lives on the UI/control thread in the command, not on the audio callback (`docs/RENDER-CHILD-WAIT.md:30-32`: "the main thread, which serves the
  control socket... A thread waiting for a CHILD PROCESS polls") |
| Supported platforms | Qt 5.15 / MSVC build | no code change, so no new API surface |

## Why it was not "fixed"

Adding a completion handler to the menu would require `render.render` to answer before it renders - the
deferred-reply transport that `render-jobs.md` records as unbuilt, and the reply change rejected there
(#5) because agents consume `path`/`sha256`/`bytes` from the same call. Until that transport exists
there is no completion event to listen for, and inventing one here would change the command's contract,
the commands snapshot and the agent surface for a non-defect.

## Commands run (EXIT codes copied from the logs in the run's log folder)

```
cd build/tests && ctest -R '^ControlRenderOutputPublish$' --output-on-failure
  -> EXIT=0, "1/1 Test #1022: ControlRenderOutputPublish .... Passed  16.49 sec"   (logs/001-...)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-149
  -> EXIT=0, 8/8 PASS                                                               (logs/002-... / logs/006-...)
cd build/tests && ctest -R '^RenderPresetMenuTest$' --output-on-failure
  -> EXIT=8, "Unable to find executable" (test target not built in this tree)       (logs/003-...)
cmake --build build --target RenderPresetMenuTest -j4
  -> EXIT=0, "Built target RenderPresetMenuTest"                                     (logs/004-...)
cd build/tests && ctest -R '^RenderPresetMenuTest$' --output-on-failure
  -> EXIT=0, "1/1 Test #632: RenderPresetMenuTest ... Passed 2.32 sec"              (logs/005-...)
```

No `git apply -R` red/green cycle exists for this unit: no product file changed (`git status` clean
apart from this report and no diff under `src/`, `include/` or `plugins/`).

## Prevention (narrow, evidence-backed)

The root cause of the finding is a *conditional* claim ("if that command follows the asynchronous
acknowledgement pattern") promoted to a bug without checking the reply contract. Narrow follow-up
proposed, not implemented here: one line in `include/RenderPresetMenu.h`'s contract comment saying the
action blocks until `render.render` returns and reports that result, the way
`docs/m0-design/render-jobs.md:88-90` already says it for the command family - so the next reader of the
call site does not have to rediscover it. No gate or test needs to change.

## Other findings

- `RenderPresetMenu.cpp` has no invoker seam (unlike `RenderRangeMenu`'s `setRenderRangeInvoker`,
  `include/RenderRangeMenu.h:58-59`), so the render action itself can only be exercised up to the output
  picker by a unit test (`tests/src/gui/RenderPresetMenuTest.cpp:136-139` covers the cancel). Not fixed
  here: it is a test-seam gap, not the reported behaviour.
- The render blocks the GUI thread for the command's declared bound (up to 630 s). Recorded as a known
  limitation (`docs/KNOWN-LIMITATIONS.md:1746-1755`, `docs/RENDER-CHILD-WAIT.md`), not this finding.

## Self-check

ASK items from `submit_check.py`, answered with this session's evidence:

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Not applicable: FALSE-POSITIVE, no product change (no file under `src/`, `include/` or `plugins/`
   changed), so there is no product change to revert. The claim rests on code and contract evidence
   above, and on the registered end-to-end test that measures the underlying contract
   (`ControlRenderOutputPublish`, EXIT=0, logs/001).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The evidence test injects the
   fault (RLIMIT_FSIZE around the instance's spawn), not a delay: `tests/control-render-output-publish.py:44-53`
   and its docstring. The one skip in it is the host without POSIX resource limits (exit 77), which is
   not taken here - the test ran and passed.
3. **The fix is at the cause and complete: every caller and sibling checked.** No fix. Callers of
   `render.render` in the product: `RenderPresetMenu.cpp:129` and `RenderRangeMenu.cpp:104` (both invoke
   and report the same returned `ControlResult`), and `MainWindow.cpp:387`/`:624`, which only tag the
   Export... actions with the command id (the export dialog renders in-process; it does not invoke the
   command). The command has one registration (`ControlCommandsProject.cpp:564`) and one handler path.
   `mastering.run`, the family's by-design async ack, is not reached from this menu.
4. **No collateral damage: old projects and saved data load as before; no new limit.** No product file
   changed, so no data path, limit or check changed; gates PASS (logs/002, logs/006).
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it.** `src/core/ControlCommandsProject.cpp:416-422` (the wait), `:468-477` (the
   failure in the same reply) and `:564` (the handler), `src/core/ControlRegistry.cpp:238` (synchronous
   `invoke`), `src/gui/RenderPresetMenu.cpp:129-132` + `:97-103` (the menu reports that value),
   `tools/mcp-zene-control/zene_control/commands_snapshot.json:27941` (the command's own "does not
   answer until it finishes"), `docs/m0-design/render-jobs.md:62` and `:88-90` (the deferred reply is
   rejected/unbuilt), `docs/KNOWN-LIMITATIONS.md:1746-1755`.
