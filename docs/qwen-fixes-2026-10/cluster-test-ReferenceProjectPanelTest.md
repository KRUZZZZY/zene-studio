ALREADY-FIXED

## Verdict evidence

The hang in `ReferenceProjectPanelTest::theButtonsOpenAndCloseTheReference` (file dialog never answered
while its `QFileSystemModel` had not listed the chosen file) is already fixed on this branch. No product
or test code was changed in this unit; the fix was present in the base and is verified below.

- `tests/src/gui/ReferenceProjectPanelTest.cpp:486-490` — `answerFileDialog()` types the path into
  `findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))`, calls `field->setText(path)`, and closes with
  `static_cast<QDialog*>(dialog)->done(QDialog::Accepted)`, not `QFileDialog::accept()`. Missing field
  rejects at `:488` instead of hanging.
- `tests/src/gui/ReferenceProjectPanelTest.cpp:107-118` — seam `FileDialogThatCannotAccept` with
  `void accept() override {}` at `:117`, reproducing Qt returning without closing while the model has
  not listed the file.
- `tests/src/gui/ReferenceProjectPanelTest.cpp:335-351` — regression slot
  `aFileDialogThatCannotAcceptIsStillAnswered()` asserts `dialog.exec() == int(QDialog::Accepted)` at
  `:349` and `dialog.selectedFiles() == {chosen}` at `:350`.
- `tests/src/gui/ReferenceProjectPanelTest.cpp:303-329` — originally hanging slot
  `theButtonsOpenAndCloseTheReference()`; its three `answerFileDialog` call sites are at `:311`
  (open), `:318` (cancel) and `:327` (refused file).
- `src/gui/ReferenceProjectPanel.cpp:159-167` — product code untouched and correct:
  `QFileDialog::getOpenFileName(...)` at `:161`, `reference.open` runs at `:163-165` only on a
  non-empty path.
- `docs/qwen-fixes-2026-10/cluster-testfix-ReferenceProjectPanelTest.md:1` documents the same unit as
  FIXED by commit `109cad65d0`; verified this session: `git merge-base --is-ancestor 109cad65d0 HEAD`
  printed `ancestor109cad65d0=yes` on HEAD `956872bb3df0170acabf500ceaa239930d4770bf`.
- Sibling consistent: `tests/src/gui/AafImportMenuTest.cpp:56-61` types into `fileNameEdit`
  (`nameTheFile`), and `:74` falls back to `done(QDialog::Rejected)` if the dialog is still visible.

## Commands and exit codes (this session)

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/test-ReferenceProjectPanelTest.r1/logs/`.
ctest run from `build/tests`.

| Command | Log | EXIT |
| --- | --- | --- |
| `cmake --build build --target ReferenceProjectPanelTest -j4` | build-1.log | 0 |
| `ctest -R '^ReferenceProjectPanelTest$' --output-on-failure` | test-1.log | 0 (Passed 5.24 s, 1/1) |
| `./ReferenceProjectPanelTest aFileDialogThatCannotAcceptIsStillAnswered` | test-2-regression.log | 0 (3 passed) |
| `./ReferenceProjectPanelTest theButtonsOpenAndCloseTheReference` | test-3-reported.log | 0 (3 passed) |
| Temporary RED: helper reverted to `selectFile(path)` + `QDialog::accept()`, rebuild (`cmake --build build --target ReferenceProjectPanelTest -j4`) | build-3-red.log | 0 |
| RED run: `timeout 45 ./ReferenceProjectPanelTest aFileDialogThatCannotAcceptIsStillAnswered` | test-4-red.log | 124 (hang in `QDialog::exec`, killed by timeout; log ends `Received signal 15`) |
| Restore helper verbatim (`git status --porcelain` / `git diff --stat` empty after restore), rebuild | build-4-green.log | 0 |
| GREEN run: `./ReferenceProjectPanelTest aFileDialogThatCannotAcceptIsStillAnswered` | test-5-green.log | 0 |
| GREEN family: `ctest -R '^ReferenceProjectPanelTest$' --output-on-failure` | test-6-family-green.log | 0 |
| `python3 .../qwen/feature_check.py <worktree>` | gates-2.log | 0, `RESULT: PASS` (all 8 rows PASS) |

Note on build-2-red.log (EXIT=2): a first RED attempt called `dialog->accept()` directly, which does
not compile (`QFileDialog::accept` is protected); corrected to `static_cast<QDialog*>(dialog)->accept()`
(virtual dispatch into the no-op override) before the RED run above. The helper was then restored
byte-identically; `git diff --stat` was empty afterwards.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no product change in this unit (ALREADY-FIXED, claim-only closure): the original fix lives
  in the test helper itself. I therefore reverted that helper hunk temporarily to the pre-fix
  `selectFile` + `QDialog::accept()` form, rebuilt (build-3-red.log, EXIT=0), and ran
  `aFileDialogThatCannotAcceptIsStillAnswered` under `timeout 45`: EXIT=124, hung inside
  `QDialog::exec` (test-4-red.log). Restored the helper exactly (empty `git diff`), rebuilt
  (build-4-green.log, EXIT=0), reran: EXIT=0 (test-5-green.log), and the full family passed
  EXIT=0 (test-6-family-green.log).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  The seam is `FileDialogThatCannotAccept` (`tests/src/gui/ReferenceProjectPanelTest.cpp:107-118`),
  whose `accept()` override at `:117` is a no-op — exactly the state Qt leaves a dialog in while
  `selectedFiles()` is empty. The test asserts the outcome (`exec()==Accepted` at `:349`,
  `selectedFiles()=={chosen}` at `:350`); the helper now closes via `QDialog::done()` (`:490`), which
  does not depend on the model, so the outcome does not depend on the helper's 10 ms appearance poke.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
  Nothing was changed in this unit. All three call sites (`:311` open, `:318` cancel, `:327`
  refused-file) go through `answerFileDialog()` (`:480-492`); the cancel case still uses `reject()`
  (`:485`). The sibling helper in `tests/src/gui/AafImportMenuTest.cpp:56-74` already types into
  `fileNameEdit` and falls back to `done(Rejected)` at `:74` rather than hanging. Product path
  `ReferenceProjectPanel::openWithDialog` (`src/gui/ReferenceProjectPanel.cpp:159-167`) was not
  changed and needs no change.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
  No source, header, command or data file was modified (`git status` clean after the temporary RED
  revert was restored; the only committed change is this report). No limit or check was added. The
  full `ReferenceProjectPanelTest` family passes (test-6-family-green.log, EXIT=0), including slots
  that save (`source.mmp`, `both.mmp`) and reopen projects.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  `tests/src/gui/ReferenceProjectPanelTest.cpp:486-490` (typed path + `QDialog::done(Accepted)`,
  reject-on-missing-field at `:488`), seam at `:117`, regression assertions at `:349-350`, call sites
  at `:311/:318/:327`; product code at `src/gui/ReferenceProjectPanel.cpp:161-165`. Ancestry of the
  original fix commit `109cad65d0` verified by `git merge-base --is-ancestor` (EXIT=0 via `yes` echo).
- **Realtime, undo and commands:** test-only verification; nothing was added on the audio thread, no
  command was added (ControlCommandsSnapshot untouched), no undo step changed. Registration unchanged:
  the test is already registered in `tests/CMakeLists.txt` (`ReferenceProjectPanelTest`, ctest #582).

## Other findings

- Pre-existing `QSKIP("this host loads no effect module")` at
  `tests/src/gui/ReferenceProjectPanelTest.cpp:285` (`copyDevicesPutsTheSelectedDevicesOnTheChosenChain`);
  not introduced here and left as is.
