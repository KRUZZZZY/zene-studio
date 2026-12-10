ALREADY-FIXED

# cluster testfix-CommandFormTest

Finding: "train: test CommandFormTest fails on the train branch". The failure was real before
commit `984e5c1e7a` and that commit repairs it. `984e5c1e7a` is an ancestor of the train branch,
and this branch's tree is identical to `050/m0-train-57` (`git diff --stat` prints nothing), so
nothing is left to change here. No product file is modified by this job; the only file added is
this report.

## Evidence

### The repair is in the branch and in the train

```
$ git show -s --format=%H 984e5c1e7a
984e5c1e7a116a298a7c71db9fbf9f81113e197d
EXIT=0
$ git merge-base --is-ancestor 984e5c1e7a 050/m0-train-57
EXIT=0
$ git diff --stat 050/m0-train-57 HEAD
EXIT=0
```

(log folder `logs/git-evidence.log`.) `984e5c1e7a` is
"fix(train-repair): Correct CommandFormTest's conflicting Grid Size footer expectation and clean
up its initialized engine at shutdown."

### Why the old assertion was wrong (the intended contract)

- `include/CommandForm.h:66` - `CommandCall::showCommandId` defaults to true, documented as
  "Off for a dialog a person opened from a menu entry that already names the command in words".
- `src/gui/CommandForm.cpp:206` - `CommandForm::addFooter` creates the `commandFormId` caption
  only when `m_call.showCommandId` is true.
- `src/gui/SessionGridMenus.cpp:313` - the launcher's `Grid Size...` entry sets
  `size.showCommandId = false` (cluster gui-1129, commit `094a2aed51`).

The footer therefore cannot be on the form that `Grid Size...` opens; the pre-repair expectation
`footnoteOf(grid).contains("session.set_grid")` contradicted the product, so the test was the
thing to repair - which `984e5c1e7a` did.

### The repaired test asserts the same contract and is not weakened

- `tests/src/gui/CommandFormTest.cpp:859` - the menu action carries
  `controlCommand == "session.set_grid"`.
- `tests/src/gui/CommandFormTest.cpp:864` - the menu-opened form has no `commandFormId` label
  (the product contract above).
- `tests/src/gui/CommandFormTest.cpp:867-868` - a default form for the same command still shows
  `Command ID: session.set_grid` (theme 4 kept for scripts).
- `tests/src/gui/CommandFormTest.cpp:846` - the scene form, opened from its own menu entry,
  still shows its id.
- `tests/src/gui/CommandFormTest.cpp` contains no `QSKIP`/`QEXPECT_FAIL`.

### RED/GREEN: the failure the finding reports, and its repair

Temporarily reversing the repair's test hunks (patch kept as `logs/repair-test.patch`):

```
$ git show 984e5c1e7a -- tests/src/gui/CommandFormTest.cpp > logs/repair-test.patch
PATCH_EXIT=0
$ git apply -R logs/repair-test.patch
REVERT_EXIT=0
$ cmake --build build --target CommandFormTest -j4        # logs/build-red.log
BUILD_RED_EXIT=0
$ cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure   # logs/test-red.log
TEST_RED_EXIT=8
```

`logs/test-red.log`:

```
FAIL!  : CommandFormTest::theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText()
         'footnoteOf(grid).contains(QStringLiteral("session.set_grid"))' returned FALSE. ()
   Loc: [../../tests/src/gui/CommandFormTest.cpp(862)]
Totals: 33 passed, 1 failed, 0 skipped, 0 blacklisted, 456ms
```

Restoring it:

```
$ git apply logs/repair-test.patch
RESTORE_EXIT=0
$ cmake --build build --target CommandFormTest -j4        # logs/build-green.log
BUILD_GREEN_EXIT=0
$ cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure   # logs/test-green.log
TEST_GREEN_EXIT=0
```

### The repaired assertion still has teeth

Temporarily deleting `size.showCommandId = false;` from `src/gui/SessionGridMenus.cpp:313`
(product patch kept as `logs/product-revert.patch`, restored with `git checkout --`):

```
$ cmake --build build --target zene CommandFormTest -j4   # logs/build-product-red.log
BUILD_PRODUCT_RED_EXIT=0
$ cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure   # logs/test-product-red.log
TEST_PRODUCT_RED_EXIT=8
FAIL!  : CommandFormTest::theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText()
         'grid->findChild<QLabel*>(QStringLiteral("commandFormId")) == nullptr' returned FALSE.
   Loc: [../../tests/src/gui/CommandFormTest.cpp(864)]
$ git checkout -- src/gui/SessionGridMenus.cpp
RESTORE_PRODUCT_EXIT=0
$ cmake --build build --target zene CommandFormTest -j4   # logs/build-product-green.log
BUILD_PRODUCT_GREEN_EXIT=0
$ cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure   # logs/test-product-green.log
TEST_PRODUCT_GREEN_EXIT=0
```

So the repaired test fails if the product behaviour it pins is reverted: the repair aligned the
test with the contract, it did not make the test vacuous.

### The test is green at HEAD

```
$ cmake --build build --target CommandFormTest -j4        # logs/build-1.log
EXIT=0
$ cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure   # logs/test-1.log
EXIT=0
1/1 Test #627: CommandFormTest ..................   Passed    1.18 sec
```

Five direct runs of `build/tests/CommandFormTest` (`logs/test-direct-1.log` .. `test-direct-5.log`)
each exited 0 with `Totals: 34 passed, 0 failed, 0 skipped, 0 blacklisted`.

## Test matrix (the area the finding names)

| path | what proves it | where |
| --- | --- | --- |
| normal | `Grid Size...` opens the form bound to `session.set_grid`, about text in words, no raw id | `CommandFormTest.cpp:856-865` |
| failure | the pre-repair expectation is the reported failure; the repaired assertion pins the contract | RED run above, `test-red.log` |
| exhaustion | no new limit or check added; the form's bounds come from the `session.set_grid` schema and are untouched | `src/core/ControlCommandsSession.cpp:318` |
| reconfiguration | the same command opened as a default form still shows the id; the scene form keeps its id | `CommandFormTest.cpp:867-868`, `:846` |
| audio thread | no audio-path code touched: `CommandForm` is a GUI dialog, nothing in this job runs per period | gates: `no new item in your files` |
| platforms | the changed lines use Qt Widgets API present in Qt 5.15 and Qt 6 (`QMenu`, `QAction::property`, `QLabel`, `findChild`); no Qt-6-only call | build on this box only (Qt 6, Linux) |

## Gates

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
feature-check kads-testfix-CommandFormTest (base 005dcb217, 0 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATES_EXIT=0
```

(log `logs/gates-final.log`; the same table was green before the report was added,
`logs/gates-baseline-1.log`.)

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."** This job has no product change (ALREADY-FIXED, `git diff --stat` empty). The
   equivalents that were run: reverting the branch's test repair makes the test fail
   (`TEST_RED_EXIT=8`, `FAIL!` at `CommandFormTest.cpp(862)`), restoring it passes
   (`TEST_GREEN_EXIT=0`); and reverting the product line the repaired test pins
   (`src/gui/SessionGridMenus.cpp:313`) makes it fail at `CommandFormTest.cpp(864)`
   (`TEST_PRODUCT_RED_EXIT=8`), restoring it passes (`TEST_PRODUCT_GREEN_EXIT=0`). Logs:
   `test-red.log`, `test-green.log`, `test-product-red.log`, `test-product-green.log`.
2. **"The test is deterministic."** No timing, sleep, wait or race: the test triggers the menu
   action synchronously (`formOpenedBy` -> `QAction::trigger`), then inspects the widget tree of
   the form it opened; there is no asynchronous work or clock input in the changed lines. Five
   consecutive runs gave the same `34 passed, 0 failed, 0 skipped` and exit 0.
3. **"The fix is at the cause and complete."** The cause was the test's stale expectation against
   the gui-1129 contract (`CommandForm.cpp:206`, `SessionGridMenus.cpp:313`); `984e5c1e7a`
   replaced it with that contract and kept the theme-4 id check where the id is shown
   (`CommandFormTest.cpp:867-868`, scene form `:846`). Siblings checked: every other menu entry
   builds its `CommandCall` without touching `showCommandId`, so it keeps the default true
   (`include/CommandForm.h:66`); `SessionGridViewTest.cpp:650` asserts the same hidden footer for
   the grid form; no other file in `tests/` mentions `session.set_grid` plus a command form
   (`tests/` grep: only `CommandFormTest.cpp:859,867,868`).
4. **"No collateral damage."** No product file is changed by this job; saves, project files and
   the control surface are untouched. The template revert above was rebuilt back and
   `git checkout --` restored the file (`RESTORE_PRODUCT_EXIT=0`, `git status --short` empty).
5. **"If your verdict is ALREADY-FIXED: the code (file:line) or the intended contract."**
   `include/CommandForm.h:66`, `src/gui/CommandForm.cpp:206`, `src/gui/SessionGridMenus.cpp:313`
   (intended contract, gui-1129) with `tests/src/gui/CommandFormTest.cpp:859,864,867-868` (what
   the test asserts), plus the ancestry evidence at the top of this report.

## Other findings

- `ctest -R 'Command'` on this tree is red for reasons outside this cluster: 7 other tests fail
  (`ControlFreezeCommandsTranscript`, `ControlClockCommands`, `ControlRoutingCommands`,
  `ControlFeedbackCommands`, `ControlPortsCommands`, `ControlPluginScanCommands`,
  `ControlMeterCommands`) and 17 are "Not Run" because their binaries are not built in this build
  tree (`logs/test-family-1.log`). `CommandFormTest` is not among them.
- `SessionGridViewTest` and `SessionGridRecordTest` are registered but their binaries are not
  built here, so the other guard of the same footer contract
  (`tests/src/gui/SessionGridViewTest.cpp:650`) did not run in this session
  (`logs/test-cf-family-1.log`).
- Qt 5.15 / MSVC / macOS builds were not run: this box has the Qt 6 Linux build only.
