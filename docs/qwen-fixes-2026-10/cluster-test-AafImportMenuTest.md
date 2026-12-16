ALREADY-FIXED

# AafImportMenuTest file-dialog driver hung on repeated openings (cluster test-AafImportMenuTest)

## Finding

The job finding for `test-AafImportMenuTest` carried no title or description
(`{"cluster": "test-AafImportMenuTest", "title": ""}`). The only defect recorded for this
test is the train hang fixed in commit
`2ebb6d81adf94654a97c40b192875ba509e8cf21`
("test(train-repair): Name the file in every AAF import dialog the test answers
(cluster testfix-AafImportMenuTest)"), whose report is
`docs/qwen-fixes-2026-10/cluster-testfix-AafImportMenuTest.md:1` (verdict `FIXED`).

## Verdict

ALREADY-FIXED on this branch. No product code changed in this job; the fix landed before
this worktree branched (the branch base `9e83f6734b` already contains `2ebb6d81ad`).

Evidence at the cited locations (all read this session):

- `tests/src/gui/AafImportMenuTest.cpp:56-61` — `nameTheFile()` types the path into the
  dialog's `fileNameEdit` field and falls back to `selectFile()` only when no field exists.
- `tests/src/gui/AafImportMenuTest.cpp:64-77` — `answerFileDialog()` accepts the dialog and,
  if it is still visible, closes it with `QDialog::done(QDialog::Rejected)` without counting
  it, so a refused answer fails `QCOMPARE` instead of hanging.
- `tests/src/gui/AafImportMenuTest.cpp:153-184` — `theDialogClosesEveryTimeItIsOpened()`
  cancels one dialog, then answers two more with a file, asserting each closed and imported
  nothing (acceptance-criterion coverage for the reconfiguration path).
- `src/gui/AafImportMenu.cpp:40-63` — product code is untouched by the prior fix and opens
  `QFileDialog::getOpenFileName()` then runs `interchange.aaf_import` with
  `start_at_first_clip=true`.

## Re-verification this session (mutant RED / GREEN)

This session reproduced the RED/GREEN pair by building a mutant of the current test file:
the fixed driver was replaced with the pre-fix `selectFile()` idiom from
`2ebb6d81ad^:tests/src/gui/AafImportMenuTest.cpp` (counting ++*answered before accept, no
`isVisible()` guard), keeping `theDialogClosesEveryTimeItIsOpened()` intact. The mutant
file was copied over `tests/src/gui/AafImportMenuTest.cpp`, built, and run; it hung inside
the second dialog until killed. The fixed file was then restored byte-for-byte
(`cp .../AafImportMenuTest-fixed.cpp.bak`, working tree clean afterwards).

Commands and EXIT codes (logs under
`/home/kruzzzzy/.config/kads/zene/state/runs/test-AafImportMenuTest.r1/logs`):

```
cmake --build build --target AafImportMenuTest -j4                                   # build-1.log     EXIT=0
cd build/tests && ctest -R '^AafImportMenuTest$' --output-on-failure                  # test-1.log      EXIT=0  (Passed 17.61 sec)
cd build/tests && timeout -s KILL 120 ./AafImportMenuTest theDialogClosesEveryTimeItIsOpened
                                                                                      # test-2-focused.log EXIT=0 (PASS, Totals: 3 passed)
cmake --build build --target AafImportTest -j4                                        # build-2.log     EXIT=0
cd build/tests && ctest -R 'AafImport' --output-on-failure                            # test-3-family.log EXIT=0 (AafImportTest + AafImportMenuTest Passed)
# mutant (pre-fix driver + new regression test):
cmake --build build --target AafImportMenuTest -j4                                    # build-3-red.log EXIT=0
cd build/tests && timeout -s KILL 90 ./AafImportMenuTest theDialogClosesEveryTimeItIsOpened
                                                                                      # test-4-red.log  EXIT=137 (hung in 2nd dialog, killed)
# restore fixed file, rebuild, rerun:
cmake --build build --target AafImportMenuTest -j4                                    # build-4-green.log EXIT=0
cd build/tests && ctest -R '^AafImportMenuTest$' --output-on-failure                  # test-5-green.log EXIT=0 (Passed 3.34 sec)
cd build/tests && ctest -R 'AafImport' --output-on-failure                            # test-6-family.log EXIT=0 (2/2 Passed)
python3 .../feature_check.py <worktree>                                               # gate-1-feature-check.log EXIT=0 (RESULT: PASS)
```

One intermediate family run before `AafImportTest` was built returned EXIT=8 with
`AafImportTest (Not Run)` / "Unable to find executable" (`test-3-family.log` first version);
after building `AafImportTest` (`build-2.log`, EXIT=0) the family passed EXIT=0. That was a
missing-binary artefact, not a test failure, and is recorded here rather than hidden.

## Self-check

1. **The regression test FAILS with the fix reverted and PASSES with it.** The regression
   test is `theDialogClosesEveryTimeItIsOpened` (`tests/src/gui/AafImportMenuTest.cpp:153-184`).
   With the pre-fix `selectFile()` driver restored as a mutant (build-3-red.log EXIT=0),
   `timeout -s KILL 90 ./AafImportMenuTest theDialogClosesEveryTimeItIsOpened` exited 137
   (`test-4-red.log`): the output stops after the second `propagateSizeHints()` warning, i.e.
   inside the second dialog's modal loop. With the filed driver restored (build-4-green.log
   EXIT=0), the module passes: `ctest -R '^AafImportMenuTest$'` EXIT=0 (`test-5-green.log`),
   and the focused function passes EXIT=0 (`test-2-focused.log`, "Totals: 3 passed, 0 failed").
   The prior lane recorded the same pair at module level (EXIT=8 Timeout without, EXIT=0
   with; `cluster-testfix-AafImportMenuTest.md:127-132`). No product file is changed by this
   verdict, so the mutant is the test file itself — the file under test in the original fix.
   The mutant is in `logs/AafImportMenuTest-mutant.cpp` for independent re-checking.
2. **The test is deterministic.** The seam is the dialog's own modal event loop: the answer
   is armed with `QTimer::singleShot(10, ...)` before `action->trigger()`
   (`AafImportMenuTest.cpp:66`), so it runs inside `getOpenFileName()`'s loop. No sleep,
   no `qWait` in the new function, and no assertion depends on elapsed time; the only
   wall-clock element is the pre-existing 100 x 10 ms budget for finding the dialog
   (`:64`), which this re-verification does not touch. RED was deterministic (137 here,
   137/137/137 in the prior lane); GREEN repeated (17.61 s, 3.34 s, 2.72 s family member).
3. **The fix is at the cause and complete.** All three call sites in this file go through the
   one helper (`:133`, `:144`, `:172`, `:179`); each counts a dialog only once it has closed.
   Siblings with the same `selectFile()` idiom were already inventoried by the fixing lane
   (`ReferenceProjectPanelTest.cpp:438-447`, `VideoClipsGuiTest.cpp:95-107`,
   `SlicerTSampleSwapGuiTest.cpp:231-246`) and belong to other clusters — out of scope here,
   listed under Other findings. No caller in this file bypasses the helper.
4. **No collateral damage.** This job changed no product code, no save/load format, no
   command and no undo state; the working tree is clean apart from this report and the
   proof manifest. The family `ctest -R 'AafImport'` passes both members EXIT=0
   (`test-6-family.log`). The LibAAF-less path is unchanged and still asserts the disabled
   entry with its status tip (`AafImportMenuTest.cpp:109-112`, `:158-163`).
5. **ALREADY-FIXED evidence.** Verdict rests on commit `2ebb6d81ad` on this branch
   (ancestor of HEAD `9e83f6734b`), the filed driver at
   `tests/src/gui/AafImportMenuTest.cpp:56-77`, the regression test at `:153-184`, and the
   measured mutant RED (137) / GREEN (0) commands above. The product entry point is at
   `src/gui/AafImportMenu.cpp:40-63`.
6. **Undo / reversibility.** No product code and no command changed in this job; nothing to
   class. The test triggers the real menu action (`AafImportMenuTest.cpp:134`, `:145`,
   `:173`, `:180`) rather than calling the command directly.
7. **Realtime.** Nothing added runs on the audio thread; no allocation, lock, wait or log
   added anywhere. The change is a report file plus the proof manifest.
8. **Portability.** No code changed in this job. The filed fix uses `findChild<QLineEdit*>`
   on the widget dialog's `fileNameEdit` (present in Qt 5 and Qt 6 widget dialogs) with a
   `selectFile()` fallback — no Qt-6-only API (see `cluster-testfix-AafImportMenuTest.md:71`).

## Other findings

- The sibling drivers noted by the fixing lane still hang the same way in their own
  clusters (`ReferenceProjectPanelTest.cpp:438-447` etc.). Not fixed here; out of scope for
  `test-AafImportMenuTest`.
- `answerFileDialog`'s 100 x 10 ms dialog-finding budget is load-dependent (pre-existing,
  noted in `cluster-testfix-AafImportMenuTest.md:161-162`). Left as is.
