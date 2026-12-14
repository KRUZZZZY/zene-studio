FIXED: `ReferenceProjectPanelTest::theButtonsOpenAndCloseTheReference` no longer hangs in the file dialog (cluster testfix-ReferenceProjectPanelTest)

## Finding

Base-green failure on fix base 050/m0-train-57: `ReferenceProjectPanelTest::theButtonsOpenAndCloseTheReference` hangs
about 300 s and is aborted. The finding attributes the hang to the Ableton Link asio scheduler.

## Verdict: REAL, fixed in the test that drives the file dialog

The Link thread exists in this process but is idle; the hang is the main thread inside a QFileDialog that is never
answered. Evidence seen this session:

- Reproduced: `./ReferenceProjectPanelTest theButtonsOpenAndCloseTheReference` stayed in the test function for minutes
  (`test-1-repro.log`, killed after 68 s with no result line).
- Main thread stack at the hang (`stack-hang-2-gdb.log:283-287`, `stack-hang-3-gdb.log`):
  `QEventLoop::exec <- QDialog::exec <- QFileDialog::getOpenFileUrl <- QFileDialog::getOpenFileName <-
  lmms::gui::ReferenceProjectPanel::openWithDialog <-
  ReferenceProjectPanelTest::theButtonsOpenAndCloseTheReference`. The dialog is up and unanswered.
- The finding's thread is real but innocent: `stack-hang-2-gdb.log` also lists `Link Main` (LWP 711) parked in
  `asio::zene_link_asio_1_38_2::detail::scheduler::run` on epoll and `Link Dispatcher` (LWP 712) idle. A `LinkSyncEngine`
  is constructed in this process (`src/core/LinkSync.cpp:160-162`); it starts no work for this test and neither thread is
  on the hang path.
- Cause, measured with a temporary probe in the helper (`probe-4.log`, `probe-5.log`). Qt's `QFileDialog::accept()` closes
  the dialog only when it can resolve a selection: while its `QFileSystemModel` has not listed the chosen file it returns
  without closing (`selectedFiles()` empty), and `QFileDialog::selectFile()` selects nothing in the same state. The probe
  shows both states in one run:
  - model ready: `after selectFile: editText='source.mmp' files='<abs path>'` / `after accept: stillModal=0`;
  - model not ready (the dialog that hung): `at accept: files=''` / `after selectFile: files=''` /
    `after accept: stillModal=1`, and it stayed empty for 9000 further answers over 100 s (`probe-5.log`).
- The old helper (`tests/src/gui/ReferenceProjectPanelTest.cpp:438-446` before this change) gave one answer per dialog
  (`selectFile` + `accept`) and treated a refused `accept()` as answered, so the dialog stayed up and only the QTest
  watchdog (300 s) ended the test. The retry it had, `triesLeft = 100` at 10 ms, only covers "the dialog has not
  appeared yet", not "the dialog is still up". It is load-dependent (the model is filled asynchronously): the same test
  passed in some runs and hung in others, which is why it is a base-green flake and not a product defect.
  `ReferenceProjectPanel::openWithDialog` itself (`src/gui/ReferenceProjectPanel.cpp:159-167`) is correct: it asks for a
  path, runs `reference.open` and shows the panel only when the command succeeded.

## Fix

`tests/src/gui/ReferenceProjectPanelTest.cpp` (test-only; no product file changed):

- `answerFileDialog()` (`:480-492`) types the path into the dialog's file name field
  (`findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))`, the field a person types into) and closes the dialog with
  `QDialog::done(QDialog::Accepted)` (`:490`), which does not depend on the model having listed the file. The cancel case
  still uses `reject()`. If the field were ever missing the helper rejects instead of leaving the dialog up, so a broken
  assumption fails the test on its own assertion instead of hanging it.
- New regression test `aFileDialogThatCannotAcceptIsStillAnswered()` (`:331-351`) with the seam
  `FileDialogThatCannotAccept` (`:105-118`): a `QFileDialog` whose `accept()` does nothing, which is the state Qt leaves
  the dialog in when it cannot resolve the file. The helper must still answer it and the panel must get the chosen path.

No header, no product code, no command and no undo step changed, so nothing else needs rebuilding or re-registering; no
command was added and the ControlCommandsSnapshot canary is untouched. The helper is test code: it does not run on the
audio thread and allocates nothing on it.

## Test matrix

| Path | What it proves | Where |
| --- | --- | --- |
| Normal path (model ready) | an answer closes the dialog and the panel opens the reference | `theButtonsOpenAndCloseTheReference` (`:303`), valued input `source.mmp` |
| Failure path (dialog cannot accept) | an answer closes a dialog whose `accept()` is refused | `aFileDialogThatCannotAcceptIsStillAnswered` (`:335`) |
| Cancelled dialog | an empty path rejects the dialog and nothing opens | `theButtonsOpenAndCloseTheReference` (`:317-322`) |
| Refused file | a file the command refuses is not shown as open | `theButtonsOpenAndCloseTheReference` (`:323-329`) |
| Exhaustion (no dialog appears) | the appearance retry stays bounded (`triesLeft`), unchanged from before | helper `:484-485`; not exercised - the call sites open the dialog synchronously |
| Reconfiguration | target combo, stale reference, failed state query | existing slots, unchanged, still pass in `test-11-family-green.log` |
| Audio thread | no product or audio-path code touched | n/a |
| Platform | `QFileDialog`, `QLineEdit`, `QTimer::singleShot(int, Functor)` are Qt 5.15 and Qt 6 API; `accept()`/`done()` overrides are allowed in both | `:105-118`, `:486-490` |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-ReferenceProjectPanelTest.r1/logs/`. All commands were run from
the worktree unless the row says `build/tests`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build test target | `CCACHE_DISABLE=1 cmake --build build --target ReferenceProjectPanelTest -j4` | build-1.log | 0 |
| Reproduce | `./ReferenceProjectPanelTest theButtonsOpenAndCloseTheReference` (killed after 68 s with no result) | test-1-repro.log | killed |
| Stack at the hang | `eu-stack -p <pid>` (ptrace refused), then `gdb -batch -ex run -ex "thread apply all bt 30"` and SIGINT | stack-hang-1.log, stack-hang-2-gdb.log, stack-hang-3-gdb.log, stack-hang-4-gdb.log | 0 (gdb) |
| Probe of the dialog state | instrumented helper, `stdbuf -o0 ./ReferenceProjectPanelTest ...` | probe-1..6.log | - |
| Build with fix + test | `CCACHE_DISABLE=1 cmake --build build --target ReferenceProjectPanelTest -j4` | build-8-fix.log | 0 |
| New test, with fix | `./ReferenceProjectPanelTest aFileDialogThatCannotAcceptIsStillAnswered` | test-5-newtest-green.log, test-10-newtest-green.log | 0, 0 |
| Reported test, with fix | `./ReferenceProjectPanelTest theButtonsOpenAndCloseTheReference` | test-6-panel-green.log | 0 |
| **4b: write patch** | `diff -u --label a/tests/src/gui/ReferenceProjectPanelTest.cpp --label b/tests/src/gui/ReferenceProjectPanelTest.cpp <without-fix copy> tests/src/gui/ReferenceProjectPanelTest.cpp > logs/fix.patch` (helper hunk only; the new test stays in the file) | fix.patch | 0 (diff exits 1 for a difference, patch written) |
| **4b: revert the fix** | `git apply -R logs/fix.patch` | - | **0** |
| **4b: rebuild** | `CCACHE_DISABLE=1 cmake --build build --target ReferenceProjectPanelTest -j4` | build-9-red.log | 0 |
| **4b: RED, new test** | `timeout 120 ./ReferenceProjectPanelTest aFileDialogThatCannotAcceptIsStillAnswered` | test-8-newtest-red.log | **124** (hung; log: "function time: 117220ms", stack `QDialog::exec` under the test) |
| **4b: RED, reported test** | `timeout 120 ./ReferenceProjectPanelTest theButtonsOpenAndCloseTheReference` | test-9-panel-red.log | **124** (hung in the dialog) |
| **4b: restore the fix** | `git apply logs/fix.patch` | - | **0** |
| **4b: rebuild** | `CCACHE_DISABLE=1 cmake --build build --target ReferenceProjectPanelTest -j4` | build-10-green.log | 0 |
| **4b: GREEN, new test** | `./ReferenceProjectPanelTest aFileDialogThatCannotAcceptIsStillAnswered` | test-10-newtest-green.log | **0** (3 passed, 0 failed) |
| Family test | `ctest -R '^ReferenceProjectPanelTest$' --output-on-failure` (from `build/tests`) | test-7-family-green.log, test-11-family-green.log | 0, 0 (100% tests passed, 1 of 1) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | **0**, `RESULT: PASS`, eight rows PASS |

The RED runs are non-zero because the process is still inside `QFileDialog::exec` when `timeout` ends it; the log of the
new test records the still-running function (`aFileDialogThatCannotAcceptIsStillAnswered function time: 117220ms`) and
the frame in `QDialog::exec`. Left alone, the QTest watchdog aborts at 300 s - the abort the finding reports, and what
every earlier run of the reported test did this session (three hangs before the fix, `test-1-repro.log`,
`probe-5.log`, `test-9-panel-red.log`).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Yes. Fix reverted
  (`git apply -R logs/fix.patch`, EXIT=0), rebuilt (build-9-red.log, EXIT=0), run: EXIT=**124** after 120 s inside
  `QDialog::exec` (test-8-newtest-red.log). Restored (`git apply logs/fix.patch`, EXIT=0), rebuilt (build-10-green.log,
  EXIT=0), run: EXIT=**0** (test-10-newtest-green.log). The reported test moves with it: EXIT=**124** without the fix
  (test-9-panel-red.log), EXIT=**0** with it (test-6-panel-green.log, test-11-family-green.log).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).** The
  answer no longer depends on the model: the path is set into the dialog's file name field and the dialog is closed with
  `QDialog::done()`, so there is nothing to wait for and no retry budget. The regression test injects the state as a seam
  - `FileDialogThatCannotAccept` (`:105-118`), whose `accept()` never closes the dialog, exactly what Qt does while
  `selectedFiles()` is empty - and asserts the outcome (`exec()` returns `Accepted`, `selectedFiles()` is the chosen
  path). Nothing in the new test measures or waits for time; the only timer is the helper's existing 10 ms poke, and the
  outcome no longer depends on how late it fires (it types into the field either way).
- **The fix is at the cause and complete: every caller and sibling checked, consistent.** Cause = the helper answered
  through `QFileDialog::accept()`, which is a no-op until the model resolves the file, and did not retry. All three call
  sites of the helper (`:311`, `:318`, `:327`) now go through the field + `done()` path, and the cancel case keeps
  `reject()`. A sibling helper with the same shape exists in `tests/src/gui/AafImportMenuTest.cpp:51-62`; it is a
  different test in a different lane and the finding names only this one, so it is reported under Other findings rather
  than changed here.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
  hit other callers that legitimately exceed it.** No product code changed: `ReferenceProject::open`,
  `ReferenceProjectPanel::openWithDialog` and every save path are untouched, so no project loads differently. No limit or
  check was added. The helper is used only by this test file.
- **Verdict is REAL, so the ALREADY-FIXED / FALSE-POSITIVE clause does not apply.** The file:line evidence for the defect
  is in Verdict above.
- **Realtime, undo, commands.** Test-only change: nothing new on the audio thread (no include, no product function
  touched), no command added, no undo step. `tests/rt-safety-scope.txt` is unaffected.
- **Registration.** No new product file (nothing to add to `tests/fork-sources.txt`); the test file is already registered
  in `tests/CMakeLists.txt:1560` and is listed as `ReferenceProjectPanelTest` (ctest test 565). No header changed, so no
  target rebuild beyond the test itself is required.

## Other findings

- `tests/src/gui/AafImportMenuTest.cpp:51-62` carries the same helper (`selectFile` + `accept`, 100 tries at 10 ms) and
  is exposed to the same hang when the dialog's model is not ready. Not fixed here: it is outside this finding's scope.
- `ReferenceProjectPanelTest::copyDevicesPutsTheSelectedDevicesOnTheChosenChain` still contains a pre-existing
  `QSKIP("this host loads no effect module")` (`:285`); it is not from this change and is left as it is.
