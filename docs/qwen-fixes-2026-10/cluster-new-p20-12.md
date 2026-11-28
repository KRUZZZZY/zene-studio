FIXED

# cluster new-p20-12: a partial `render.sections` failure names the files already written

## Verdict and evidence

REAL. In `render.sections` (`src/core/ControlCommandsRenderSections.cpp`, loop at `renderSections`), each section is rendered in turn through `render.render` and its entry is appended to `files`. When a later section failed, the handler returned `ControlResult::failure(...)` with only that section's message and dropped `files`. The earlier files stay on disk (render.render has already published them), so the caller got no way to find them. The wire error is only `{kind, message}` (`src/core/ControlServer.cpp:77-80`), so a result list cannot ride along without changing the protocol for every command.

## Fix

Contract chosen: return the completed file list with the failure (the finding's first option). Staging the whole batch would change the render path for every caller; this does not.

`src/core/ControlCommandsRenderSections.cpp`:
- `writtenFilesNote(files)`: when earlier sections were written, the failure message gets `; N earlier section file(s) were already written and stay on disk: <path>, <path>`. Empty when nothing was written, so a first-section failure reads exactly as before.
- `sectionFileEntry(section, rendered)`: the existing entry construction moved out of the loop unchanged (keeps the function's complexity down).
- The error kind is still the failed render's own kind. No argument, schema or command is added or changed (the description text is untouched), and the success reply is unchanged.

Siblings checked: `render.stems` (`ControlCommandsRenderStems.cpp`) is a different command and not part of this finding; the GUI caller (`src/gui/RenderRangeMenu.cpp:121`) shows the message, so it now shows the written paths too.

## Regression test

`tests/control-render-sections.py`, new `check_partial_failure_names_written_files`, called last in `run_checks`. It adds `Finale` and a section whose name is 300 characters (its file name is longer than any filesystem's 255-byte limit, so its render fails with no timing or other setup), exports `[Finale, long]`, and checks: the reply is a typed error, `Finale.wav` is on disk, and the error message contains the full path of `Finale.wav`. Deterministic: no sleeps, no timestamps; the failure is a fixed property of the file name.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-12.r1/logs/`)

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED (test added, product unchanged) | `ctest -R ControlRenderSections -V` (from `build/tests`) | `test-red-1.log` | 8; line 76 `the error reply names the file already written FAILED`; the other new checks `ok` |
| Build with fix | `cmake --build build --target zene -j4` | `build-green-1.log` | 0 |
| GREEN | `ctest -R ControlRenderSections -V` | `test-green-1.log` | 0, `100% tests passed out of 1`; new checks lines 74-76 `ok` |
| Save hunk | `git diff -- src/core/ControlCommandsRenderSections.cpp > fix.patch` | `fix.patch` | 0 |
| Reverse hunk | `git apply -R fix.patch` | | 0 |
| Build without fix | `cmake --build build --target zene -j4` | `build-red-2.log` | 0 |
| RED | `ctest -R ControlRenderSections -V` | `test-red-2.log` | 8, `0% tests passed, 1 tests failed out of 1`; line 76 `the error reply names the file already written FAILED` |
| Restore hunk | `git apply fix.patch` | | 0 |
| Build with fix | `cmake --build build --target zene -j4` | `build-green-2.log` | 0 |
| GREEN | `ctest -R ControlRenderSections -V` | `test-green-2.log` | 0, `100% tests passed out of 1` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0, all 8 rows PASS, `RESULT: PASS` |

The whole `ControlRenderSections` transcript passes with the fix, including the earlier existing-file refusal checks (new-p20-13), so those behaviours are unchanged.

## Self-check

- **Test fails without the fix, passes with it:** yes, see `test-red-2.log` (EXIT 8) and `test-green-2.log` (EXIT 0). The red run builds and runs against code that exists on the base; only the behaviour assertion fails.
- **Deterministic:** no timing, sleeps or races; the failing section fails by file-name length.
- **Complete and consistent:** one handler writes section files; the only caller path with a message to show is the control reply and the GUI menu, both reading `errorMessage`.
- **No collateral damage:** success replies, error kinds, schema and the first-section-failure message are unchanged; no saved data is read or written; no control command added; no audio-thread code touched.
- **Gates:** `feature-check-1.log` shows no FAIL.
- **Delegation:** Haiku ran the red ctest, the build plus green ctest, and the revert/rebuild/restore proof sequence. I read the logs myself for the green run and the exit codes. I wrote the test and the fix.

## Other findings

None new in this session.

## Self-check: sibling commands

Only `render.sections` changed. `render.render` is called by it and is untouched (its failures are still passed through with their own kind). `render.stems` has its own loop and reply (a separate finding if it has the same shape; not changed here). `render.convert`, `render.queue_add`, `render.queue_bounce`, `render.queue_cancel`, `render.queue_clear`, `render.queue_list`, `render.queue_report` and `render.realtime` do not call `render.sections` or share the changed helpers (`writtenFilesNote`, `sectionFileEntry` are in this file's anonymous namespace), so they are not affected.
