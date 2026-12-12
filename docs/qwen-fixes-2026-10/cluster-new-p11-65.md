FIXED

# cluster new-p11-65: `stem.model_download` blocked all control commands during the transfer

new-p11-65: FIXED

## Decision: REAL

- The handler `stemModelDownloadCommand` (`src/core/ControlCommandsStemModel.cpp`) called
  `control::stemModelDownload`, which called `StemModelStore::download(...)` synchronously
  (`src/core/ControlStemModel.cpp:148` before the fix). That download is a QNetworkAccessManager GET on a
  local QEventLoop (`src/core/StemModelStore.cpp:352-383`).
- Every command handler runs on the UI thread (`ControlRegistry::runOnUiThread`,
  `src/core/ControlRegistry.cpp:219-230`). So the control surface could not answer `control.ping` or any
  other command until the transfer ended.
- The tree recorded this as a defect, not as intended behaviour:
  - The old row text in `src/core/ControlReversibilityTableStems.cpp:119-129` said "the surface does not answer - control.ping included".
  - `docs/KNOWN-LIMITATIONS.md:1876-1879` called it "the **same** defect" as the child-process renders, with "the deferred-reply fix ... **not built in this release**".
  - It is not one of the AGENTS.md by-design items.

## Fix (at the cause, no new control commands)

`src/core/ControlStemModel.cpp`, `control::stemModelDownload`:

- **Synchronous refusals are unchanged.** HTTPS-only and pinned-spec refusals still answer synchronously, with the same messages.
- **Calls that need no transfer still answer synchronously, exactly as before:**
  - a verified file already in place (`fetched: false`);
  - offline mode (the store's own refusal, `LMMS_STEM_OFFLINE`).
- **Any other call now starts a background task** and returns at once with `name`, `path`, `sha256`, `model_card_url`, `task` (`model-download-<id>`), `task_id` and `verified: false`.
  - The transfer runs on a QThreadPool worker. The pool is never destroyed (the PeakJobs pattern), and on `aboutToQuit` it cancels every live job and drains.
  - The task reports through `TaskCenter`: kind `model_download`, progress through the probe atomic, cancel through `StemModelStore::download`'s existing cancel flag.
  - It ends Done, Failed (with the store's reason as status) or Cancelled.

Siblings kept consistent:

- `src/core/ControlCommandsRenderQueue.cpp`:
  - `taskAreaId` maps `model_download` to `model-download-%1`, so `app.tasks` lists the task.
  - `taskCancel` routes the `model-download-` prefix to `cancelTaskAreaTask`, so `app.task_cancel` stops it.
  - Both descriptions name the new kind.
- `src/core/ControlCommandsStemModel.cpp`: the description and doc comment no longer state the blocking bound, and the result schema gains `task` and `task_id`. No command was added or removed, so the `ControlCommandsSnapshot` id canary passes (log 21).
- `src/core/ControlReversibilityTableStems.cpp`: the row is updated. The class is still NotMutating and not reversible.
- `docs/KNOWN-LIMITATIONS.md`: the bullet is updated.
- `stem.job_start`'s first-use fetch already ran on the job worker. It is untouched.

Contract change, which is the fix itself:

- A performing call now reports success when the transfer starts, not when the file is in place.
- A network, verify or mkpath failure arrives as a `failed` task row with its reason, instead of a synchronous `refused` error.
- No caller in the tree depends on the old synchronous success. The other references are in `tests/stem_commands_lib.py`, `tests/control-stem-commands.py`, `tests/agent-surface-gate.py` and `ScriptCommandBridgeTest`. They exercise only the offline refusal and the file-in-place paths, which are unchanged.

Threading:

- The job table (`g_liveDownloads`) is touched only on the main thread.
- The worker shares only the job's atomics (`cancel`, `progress`), plus `TaskCenter::progress` and `TaskCenter::finish`, which TaskCenter documents as callable from any thread (it posts them to the main thread).
- Nothing touches the audio thread.
- Local TSan does not run on this box. This is reasoned from the design, not measured.

## Regression test

`tests/src/core/StemModelDownloadTaskTest.cpp`, ctest `StemModelDownloadTaskTest`, registered in the `LMMS_HAVE_STEM_SPLIT` block of `tests/CMakeLists.txt` and in `tests/fork-sources.txt`.

- The test runs a local HTTPS server (a self-signed cert made by the `openssl` CLI, the same approach as `StemModelStoreTest`), and drives the registered commands.
- It needs no sleeps and makes no timing assertions. Completion is awaited with `QTRY_*` ceilings on the app.tasks row.
- The server's handler runs on the main thread. With a background transfer it can therefore only run after the command has answered.
  - If it finds the command has not answered yet (the bug), it answers at once.
  - So the unfixed build fails fast instead of hanging.

Matrix:

| Path | Test function | Without fix | With fix |
|---|---|---|---|
| normal: answers at once with a task, listed active, `control.ping` answers during the transfer, then done and verified, no partials | `aPerformingDownloadAnswersAtOnceWithATask` | FAIL | PASS |
| failure: wrong bytes give a `failed` row with a reason, no file, no partials | `aFailedTransferEndsTheTaskFailedAndLeavesNoFile` | FAIL | PASS |
| cancel / exhaustion: a held transfer is cancelled through `app.task_cancel`, giving `cancelled`, no file, no partials | `cancellingThroughAppTasksStopsTheTransfer` | FAIL | PASS |
| unchanged: a verified file in place answers synchronously with `fetched:false`, no task, no request | `aFileAlreadyInPlaceStillAnswersSynchronously` | PASS | PASS |
| unchanged: offline is refused synchronously, no task row | `anOfflineCallIsStillRefusedSynchronously` | PASS | PASS |

- **Reconfiguration:** each case uses its own destination directory and model name. A second download of the same model is safe, because the store stages every attempt in its own `.part.<uuid>` file.
- **Platform:** the test uses only the Qt Network and SSL APIs that `StemModelStoreTest` already uses on the same targets, and the production code uses QThreadPool, TaskCenter and std atomics. No Qt-6-only API was added.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-65.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target zene -j4` / `cmake --build build --target StemModelDownloadTaskTest -j4` | 0 / 0 | 01a-build-zene-red.log, 01-build-red.log |
| RED test | `cd build/tests && ctest -R StemModelDownloadTaskTest --output-on-failure` | 8 | 02-test-red.log |
| GREEN build | same two targets | 0 / 0 | 03-build-zene-green.log, 04-build-test-green.log |
| GREEN test | `ctest -R StemModelDownloadTaskTest --output-on-failure` | 0 | 05-test-green.log (plus 3 repeats, 05b-repeat-1..3.log, each 0) |
| family | `ctest -R StemModelStore` / `-R PeakJobs` / `-R ControlStem` / `-R StemSplitBackground` | 0 / 0 / 0 / 0 | 07-, 08-, 09-, 010-family-*.log (`ControlStemCommands` skips with exit 77 because this host has no python onnxruntime) |
| 4b revert | `git diff -- src/core/ControlStemModel.cpp src/core/ControlCommandsStemModel.cpp src/core/ControlReversibilityTableStems.cpp src/core/ControlCommandsRenderQueue.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | |
| 4b revert run | rebuild zene + test, then `ctest -R StemModelDownloadTaskTest --output-on-failure` | builds 0 / 0, test **8** | 11-, 12-build-*-revert.log, 13-test-revert.log ("Totals: 4 passed, 3 failed"; "the reply carries no 'task' (model-download-<id>): the transfer ran inside the command") |
| 4b re-apply | `git apply .../logs/fix.patch` | 0 | |
| 4b re-apply run | rebuild zene + test, then `ctest -R StemModelDownloadTaskTest --output-on-failure` | builds 0 / 0, test **0** | 14-, 15-build-*-reapply.log, 16-test-reapply.log |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, RESULT: PASS (all 8 rows PASS) | 20-feature-check.log |
| canaries | `ctest -R "ControlCommandsSnapshot\|Reversibility\|StemModelDownloadTask\|AgentSurface" --output-on-failure` | 8 | 21-canaries.log: `ControlCommandsSnapshot` Passed, `StemModelDownloadTaskTest` Passed. Five of those tests are not built in this tree ("Not Run"). `ControlReversibilityTranscript` failed at `plugin.load` of `ladspaeffect`: "the LADSPA host plugin 'ladspaeffect' is not in this build" (an environment fact, unrelated to this change, see Other findings) |

Delegation:
- Sonnet wrote the regression test and implemented the fix from my design, and ran RED, GREEN, 4b and the family runs.
- Haiku ran the feature gate and the canary ctests and summarised them.
- I did the diagnosis, the design, the review of the diff and logs, this report, the proof manifest and the commit.

## Self-check

Answers to `submit_check.py` (log 22-submit-check.log).

- **Gates.** The first `submit_check` run reported FAIL on `fork-sources` and `all-sources-reproduce`. Committing the new test file meant `tests/all-sources.txt` no longer matched its own recipe: it lacked `tests/src/core/StemModelDownloadTaskTest.cpp`.
  - I added that one path at its sorted position.
  - `bash tests/all-sources-reproduce.sh` then gave EXIT 0, "REPRODUCES: the entry list in all-sources.txt is the recipe's own output." (23-all-sources-reproduce.log).
  - The re-run of the gates is in 24-feature-check.log, and the final `submit_check` run is in 25-submit-check.log.
- **The test fails with the fix reverted and passes with it.**
  - `git apply -R logs/fix.patch`, then rebuild, then `ctest -R StemModelDownloadTaskTest` gave EXIT 8 (13-test-revert.log: "Totals: 4 passed, 3 failed").
  - `git apply logs/fix.patch`, then rebuild, then the same ctest gave EXIT 0 (16-test-reapply.log).
- **Determinism.** The test has no sleeps and no wall-clock assertions.
  - The seam is the local HTTPS server's request handler, which runs on the test's main thread, together with the `m_commandAnswered` flag the test sets around `invoke()`.
  - With the fix, no request can be served before the command answers. That makes the "row is still active and `control.ping` answers" checks deterministic: nothing can finish before the main loop turns, because the server and TaskCenter's finish both need it.
  - Without the fix, the handler sees the flag still false and answers at once, so the run fails instead of hanging.
  - Completion is awaited with `QTRY_*` ceilings on the app.tasks row. These are a bound, not a timing check.
  - The payload is injected: "abc", with the FIPS 180-2 SHA-256 vector and size 3.
  - Three repeat GREEN runs all gave EXIT 0 (05b-repeat-1..3.log).
- **At the cause and complete.**
  - The blocking call was `StemModelStore::download` inside `control::stemModelDownload`, and that is where the change is. `stemModelDownloadCommand` is its only caller (`src/core/ControlCommandsStemModel.cpp`).
  - The task id flows into `app.tasks` and `app.task_cancel` (`taskAreaId` and `taskCancel` in `src/core/ControlCommandsRenderQueue.cpp`), and both were updated.
  - Its sibling `stem.model_get_state` performs no transfer (a hash is a local read). It is unchanged.
  - `stem.job_start`'s first-use fetch (`StemModelStore::fetchDefaultModelIfMissing`) already ran on the job worker. It is unchanged.
  - The row in the reversibility table, the command description, the result schema and `docs/KNOWN-LIMITATIONS.md` now state the new behaviour.
- **No collateral damage.**
  - No project or save format is touched: this is a model-store artefact path only.
  - Refusals (HTTPS, unpinned, offline) and the verified-in-place success still answer synchronously, with the same messages. The test cases `aFileAlreadyInPlaceStillAnswersSynchronously` and `anOfflineCallIsStillRefusedSynchronously` cover this, as do the unchanged python proofs that drive those paths.
  - No limit was added. The pool runs two transfers at once; further calls are queued, not refused.
  - No command id was added or removed, and `ControlCommandsSnapshot` passed (21-canaries.log).
  - Nothing runs on the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The evidence that the bug was real is in "Decision" above: `src/core/ControlStemModel.cpp:148` before the fix, and `src/core/ControlRegistry.cpp:219-230`.
- **Sibling commands in the changed command files.**
  - `app.tasks` and `app.task_cancel` were changed on purpose: they now list and cancel `model-download-<id>`. The existing prefixes are untouched: `render-`, `library-scan`, `stem-`, `plugin-scan-`, `peak-` and `stem-prepare-`. `model-download-` cannot collide with the `stem-` prefix test.
  - These are unaffected because they neither read TaskCenter rows nor start downloads: `app.about`, `app.ask`, `app.help`, `app.online_help`, `app.tour`, `app.tours`, `app.update_check_get`, `app.update_check_run`, `app.update_check_set`, `app.version`, `app.whats_new`, `mastering.get_state` and `mastering.list_candidates`.
  - The edit in `ControlCommandsRenderQueue.cpp` is limited to `taskAreaId`, `taskCancel` and the two description strings.
- **Skips.** The new test has no `QSKIP` or `QEXPECT_FAIL`. If `openssl` is missing it fails with `QVERIFY2`, not a skip.
- **Complexity and file length.** feature_check reports "complexity: no new item in your files" and "file-length: no new item in your files". The test file is about 383 lines, and `ControlStemModel.cpp` is 316.

## Other findings

- `ControlReversibilityTranscript` fails in this build tree because the LADSPA host plugin `ladspaeffect` is not built (`tests/control-reversibility-transcript.py:343` calls `plugin.load`). This is unrelated to `stem.model_download`, and was not fixed here.
- `render.render` and the bounce/freeze commands still carry the same blocking wait that `docs/RENDER-CHILD-WAIT.md:120-126` records. They are outside this cluster.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` still holds the old `stem.model_download` description text. The canary compares ids only, so it passes. Regenerating the snapshot is left to whoever next refreshes it.
