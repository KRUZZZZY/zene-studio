FIXED

# AafImportMenuTest hung on the train: its file-dialog driver never closed the second dialog (cluster testfix-AafImportMenuTest)

## Finding

`train: test AafImportMenuTest fails on the train branch`.

## Verdict

REAL, fixed. The defect is in the test's file-dialog driver, not in product code: no product file changed.
`AafImportMenuTest` did not fail an assertion - it hung inside the second file dialog until ctest killed it.

## Reproduction before any edit

- `ctest -R '^AafImportMenuTest$'` from `build/tests` printed `Start 568: AafImportMenuTest` and nothing more; it was
  still running when the shell timeout stopped it after 300 s (`logs/test-1-repro.log`).
- `timeout -s KILL 90 ./AafImportMenuTest -v2` exited 137. The output stops after `QVERIFY(file1.open(...))`
  (`tests/src/gui/AafImportMenuTest.cpp:126` at HEAD) with a second `This plugin does not support propagateSizeHints()`
  - the second dialog is up and never closes (`logs/test-3-verbose-direct.log`).

## Cause

At HEAD, `tests/src/gui/AafImportMenuTest.cpp:51-62` answered a dialog with `QFileDialog::selectFile(path)` (`:59`) and
then `accept()` (`:60`).

A Qt 6.12 widget `QFileDialog` closes only when its selection names a file. `QFileDialog::accept()` is the protected
virtual override that checks the selection (Qt 6.12 docs, `qfiledialog.html`), so the cast to `QDialog*` still lands
there; with no file named it returns without closing the dialog, and `QFileDialog::getOpenFileName()`'s modal event loop
never ends. `selectFile()` names a file only when the dialog's own file-system model already lists the file's directory;
otherwise it moves the dialog to that directory - which clears the file-name field - and no file is named.

Measured with a Qt 6.12.0 probe of the same widget dialog in `ExistingFile` mode (the product's mode), offscreen:
`logs/probe/filedialog_probe.cpp`, built `BUILD_EXIT=0` with
`g++ -std=c++20 -fPIC filedialog_probe.cpp -o filedialog_probe $(pkg-config --cflags --libs Qt6Widgets)`, run with
`QT_QPA_PLATFORM=offscreen timeout -s KILL 60 ./filedialog_probe` -> `RUN_EXIT=0`, output in
`logs/probe/probe-run.log`:

| dialog in the process | how it was answered | file-name field afterwards | `selectedFiles()` | `accept()` closed it |
|---|---|---|---|---|
| 1st | `selectFile()` | `not-an-aaf.aaf` | the file | yes (`exec=1`) |
| 2nd | `selectFile()` | empty | empty | no - `visible=1`, `exec=0` after the probe's watchdog |
| 3rd | `setText()` on the field | the file | the file | yes (`exec=1`) |

The product is not at fault: `src/gui/AafImportMenu.cpp:40-63` adds the menu entry and, when triggered, calls
`QFileDialog::getOpenFileName()` and runs `interchange.aaf_import` with `start_at_first_clip = true` on the returned
path. A person names the file by typing into that field or clicking a row in the view; both set a real selection.

## Fix

`tests/src/gui/AafImportMenuTest.cpp` only:

- `nameTheFile()` (`:56-61`) types the path into the dialog's `fileNameEdit` - what a person does - and falls back to
  `selectFile()` when the dialog has no such field (a platform dialog).
- `answerFileDialog()` (`:64-77`) names the file, accepts, and if the dialog is still visible closes it with
  `QDialog::done(QDialog::Rejected)` and does not count it, so a dialog that refuses the answer fails the caller's
  `QCOMPARE(answered, 1)` with a message instead of hanging the suite.
- new `theDialogClosesEveryTimeItIsOpened()` (`:153-184`): cancels one dialog, then answers two more with a file,
  asserting each closed and imported nothing.

## Test matrix

| path | case | assertion |
|---|---|---|
| normal | dialog cancelled | `answered == 1`, no track added |
| normal | dialog answered with a file the command refuses (not an AAF) | `answered == 1`, no track added |
| reconfiguration | the dialog opened again after a cancelled dialog, twice | `answered == 1` on each opening, no track added |
| failure | a dialog that does not take the answer | the guard closes it and does not count it, so the test fails on `QCOMPARE` instead of hanging |
| exhaustion | the poll gives up after `triesLeft` (100 x 10 ms, pre-existing) | `trigger()` returns without a dialog, `QCOMPARE(answered, 1)` fails |
| audio thread | not applicable: test-only change, nothing on the audio path, no product code |
| platforms | `fileNameEdit` exists in the widget dialog of Qt 5 and Qt 6; the fallback keeps a dialog without it working; no Qt-6-only API added |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-AafImportMenuTest.r1/logs`.

RED, new test against the old driver (build `logs/build-2-red.log`, then `logs/build-3-red.log`):

```
cd <worktree> && cmake --build build --target AafImportMenuTest -j4      # logs/build-3-red.log        EXIT=0
cd <worktree>/build/tests && timeout -s KILL 90 ./AafImportMenuTest theDialogClosesEveryTimeItIsOpened
    # logs/test-5-red-run-1.log  EXIT=137
    # logs/test-5-red-run-2.log  EXIT=137
    # logs/test-5-red-run-3.log  EXIT=137
```

GREEN with the fix (`logs/build-4-green.log`, `logs/build-6-refixed.log`):

```
cd <worktree> && cmake --build build --target AafImportMenuTest -j4      # logs/build-4-green.log      EXIT=0
cd <worktree>/build/tests && timeout -s KILL 200 ./AafImportMenuTest theDialogClosesEveryTimeItIsOpened
    # logs/test-6-green-focused.log                                        EXIT=0 (3 dialogs answered, 0 failed)
cd <worktree>/build/tests && ctest -R '^AafImportMenuTest$' --timeout 300 --output-on-failure
    # logs/test-7-green-module.log                                         EXIT=0 (Passed 4.63 sec)
cd <worktree>/build/tests && ctest -R 'AafImport' --timeout 600 --output-on-failure
    # logs/test-8-green-family.log                                         EXIT=0
    #   AafImportTest Passed 2.93 sec; AafImportMenuTest Passed 42.95 sec
```

Step 4b - the test catches the bug (`logs/step4b-this-session.txt`). This job's fix is in the test's driver and no
product file changed, so the patch reverts the file under test:

```
cd <worktree> && git diff -- tests/src/gui/AafImportMenuTest.cpp > logs/fix.patch        DIFF_EXIT=0
cd <worktree> && git apply -R logs/fix.patch                                             REVERT_EXIT=0
cd <worktree> && cmake --build build --target AafImportMenuTest -j4
    # logs/build-5-unfixed.log                                                        BUILD_UNFIXED_EXIT=0
cd <worktree>/build/tests && ctest -R '^AafImportMenuTest$' --timeout 120 --output-on-failure
    # logs/test-9-unfixed.log                                     CTEST_UNFIXED_EXIT=8 (AafImportMenuTest (Timeout))
cd <worktree> && git apply logs/fix.patch                                                REAPPLY_EXIT=0
cd <worktree> && cmake --build build --target AafImportMenuTest -j4                      BUILD_REFIXED_EXIT=0
cd <worktree>/build/tests && ctest -R '^AafImportMenuTest$' --timeout 300 --output-on-failure
    # logs/test-10-refixed.log                                    CTEST_REFIXED_EXIT=0 (Passed 5.45 sec)
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
    # logs/gate-1-feature-check-this-session.log   EXIT=0
    # PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
    # doc-figures, complexity (no new item), file-length (no new item); RESULT: PASS
```

## Self-check

1. **The regression test fails with the fix reverted and passes with it.** Reverting the file under test
   (`git apply -R logs/fix.patch`, `REVERT_EXIT=0`, rebuild `BUILD_UNFIXED_EXIT=0`) makes
   `ctest -R '^AafImportMenuTest$' --timeout 120` end in `AafImportMenuTest (Timeout)`, `CTEST_UNFIXED_EXIT=8`
   (`logs/test-9-unfixed.log`). Reapplying (`REAPPLY_EXIT=0`, `BUILD_REFIXED_EXIT=0`) makes the same command pass,
   `CTEST_REFIXED_EXIT=0` (`logs/test-10-refixed.log`). With the new test function alone against the old driver:
   137/137/137 (`logs/test-5-red-run-{1,2,3}.log`); with the fix: 0 (`logs/test-6-green-focused.log`).
2. **The test is deterministic.** The seam is the dialog's own modal event loop: the answer is armed with
   `QTimer::singleShot(10, ...)` *before* `action->trigger()`, so it runs inside `getOpenFileName()`'s loop; there is no
   `sleep`, no `qWait`, and nothing new measures elapsed time. The new assertions are synchronous - the dialog's
   `isVisible()` directly after `accept()` and the closed-dialog count. The RED was deterministic 3/3 (137) and the
   GREEN 2/2 (0). The only wall-clock element left is the pre-existing `triesLeft` (100 x 10 ms) budget for finding
   the dialog at all, which this change does not touch and which no new assertion depends on.
3. **The fix is at the cause and complete.** All three call sites in this file go through the one helper
   (`:133`, `:144`, `:172`, `:179`), and each counts a dialog only once it has closed: the cancel path counts after
   `reject()`, the file path after confirming the dialog closed. Siblings checked: `tests/src/gui/ReferenceProjectPanelTest.cpp:438-447`,
   `tests/src/gui/VideoClipsGuiTest.cpp:95-107` and `tests/src/gui/SlicerTSampleSwapGuiTest.cpp:231-246` each carry
   their own copy of the `selectFile()` idiom. ReferenceProjectPanelTest hangs the same way (see Other findings); it
   belongs to another cluster and is untouched here. The other two are not built in this tree
   (`Unable to find executable`), so I could not run them.
4. **No collateral damage.** The change is confined to one test's dialog driver: no product code, no save/load format,
   no command, no undo state, no limit that another caller could exceed. The other test in the family, `AafImportTest`,
   still passes (`logs/test-8-green-family.log`). The LibAAF-less path of the test is unchanged and still asserts the
   disabled entry with its status tip.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED.

## Other findings

- `ReferenceProjectPanelTest` hangs on the same Qt behaviour: `ctest -R '^(ReferenceProjectPanelTest|VideoClipsGuiTest|SlicerTSampleSwapGuiTest)$' --timeout 240`
  ended `EXIT=8` with `ReferenceProjectPanelTest ***Timeout 240.12 sec` (`logs/test-11-siblings.log`), the run stopping
  in `theButtonsOpenAndCloseTheReference()`. Its own `answerFileDialog` (`tests/src/gui/ReferenceProjectPanelTest.cpp:438-447`)
  still calls `dialog->selectFile(path)` at `:444`, and it answers three dialogs (`:295`, `:302`, `:311`). Same cause,
  different cluster - not fixed here.
- The same run reports `SlicerTSampleSwapGuiTest` and `VideoClipsGuiTest` as `Not Run` because their binaries are not
  built in this tree (`Unable to find executable: .../build/tests/SlicerTSampleSwapGuiTest`). Not a result about them.
- `answerFileDialog`'s 100 x 10 ms budget for finding a dialog is load-dependent (already noted in
  `docs/qwen-fixes-2026-10/cluster-new-p9-383.md:73`); left as it is.
