FIXED

# cluster-ci-a70284ef7d26941c-port: Port: CI regression, build / macos-x86_64

ci-a70284ef7d26941c-port: FIXED

## What was wrong and what this commit does

The original hosted `macos-x86_64` failure was a Qt 5 test-source compile error:
`tests/src/gui/RowTableViewTest.cpp` called `QAbstractItemView::itemDelegateForIndex`, which
Qt 6 introduced and Qt 5.15 does not have. That exact Qt 5 compile error is already repaired
on this branch by ancestor `f3b5426267a4c253cb6c30cfa857554a574895ab`
(`git merge-base --is-ancestor ... HEAD` EXIT=0 in `logs/evidence-2.log`), which replaced both
calls with Qt 5's `itemDelegate(const QModelIndex&)`.

The accepted sibling fix (`26a5b4d572`, cluster `ci-1755c410599471fe-port`) is a version-guarded
port, not an unconditional Qt 5 spelling: Qt 6 marks `itemDelegate(index)` deprecated, so the
Qt 6 side must use `itemDelegateForIndex(index)`. The branch had only the unconditional Qt 5
half, and its portability check accepted that spelling. This commit applies the accepted port
exactly:

* `tests/src/gui/RowTableViewTest.cpp:32-40` adds `rowDelegate()`; `QT_VERSION >= 6` uses
  `itemDelegateForIndex(index)`, Qt 5 uses `itemDelegate(index)`.
* `tests/src/gui/RowTableViewTest.cpp:64,67` route both inserted-row assertions through it.
* `tests/train-51-portability-check.py:69-135` extracts the helper and the shipped assertions,
  compiles them against Qt 5.15 and Qt 6 with `-Werror=deprecated-declarations`, requires
  exactly two `rowDelegate(view, ...)` calls and no direct `itemDelegate` in the assertions
  (`:91-96`), and keeps both negative controls:
  * `:128-129` the Qt 5 branch spelled `itemDelegateForIndex` must fail on Qt 5;
  * `:133-135` the Qt 6 branch spelled `itemDelegate(index)` must fail on Qt 6 with a
    `deprecated` diagnostic.

The result is blob-identical to the accepted sibling: local `RowTableViewTest.cpp` is
`a3c5a749219a8732c98681e0da04e09311d2d30b` and the checker is
`90d29c1fd39aba86549f34597917622663ea5b31`, equal to the two files in `26a5b4d572`
(`logs/evidence-2.log`).

## Test matrix

| path | coverage | evidence |
| --- | --- | --- |
| normal, Qt 6 | `RowTableViewTest` builds and the family passes 2/2 | `logs/build-5-green.log` EXIT=0; `logs/test-5-green.log` EXIT=0 |
| normal, Qt 5 | full Qt 5.15.19 `moc` + `c++` translation-unit build of `RowTableViewTest.cpp` and `RowTableView.cpp`, offscreen run | `logs/test-4-qt5-tu.log`: `MOC_HEADER_EXIT=0`, `MOC_TEST_EXIT=0`, `COMPILE_EXIT=0`, `RUN_EXIT=0`, `Totals: 6 passed, 0 failed` |
| failure, Qt 5 spelling | helper's Qt 5 branch replaced with `itemDelegateForIndex` must fail on Qt 5 | `logs/check-5-green.log`: `PASS row-qt5-original: failed as expected` |
| failure, Qt 6 spelling | helper's Qt 6 branch replaced with deprecated `itemDelegate(index)` must fail on Qt 6 with a `deprecated` diagnostic | `logs/check-5-green.log`: `PASS row-qt6-deprecated-original: failed as expected` |
| exhaustion | not applicable: compile-time `QT_VERSION` selection, no runtime resource or capacity path | - |
| reconfiguration | not applicable: no model, plugin or device reconfiguration path changes | - |
| audio thread | not applicable: test sources and a compiler probe only; no render, play, mixer or period path is touched | - |
| supported platforms | helper uses only `QT_VERSION_CHECK`, `QModelIndex`, `QAbstractItemDelegate`; proof covers Qt 5.15.19 and Qt 6.12.0 | `logs/evidence-2.log`, `logs/test-4-qt5-tu.log` |

## Commands and EXIT codes (copied from the logs)

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/ci-a70284ef7d26941c-port.r4/logs/`.

The fix is already committed on this branch as `bb6b77b17a` (port of `26a5b4d572`); the
round-4 re-verification below runs against that commit with a clean working tree.

| step | command | EXIT |
| --- | --- | ---: |
| build, fix present | `cmake --build build --target RowTableViewTest -j4 > logs/build-5-green.log 2>&1` | 0 |
| family, fix present | from `build/tests`: `ctest -R '^(RowTableViewTest\|Train51Portability)$' --output-on-failure > logs/test-5-green.log 2>&1` | 0 (2/2 passed) |
| raw checker | `TMPDIR=logs/tmp-check-5 python3 tests/train-51-portability-check.py --source-root "$PWD" > logs/check-5-green.log 2>&1` | 0 (all 12 probes) |
| ancestry | `git merge-base --is-ancestor f3b5426267... HEAD > logs/evidence-2.log` | 0 |
| blob equality | `git hash-object` of both files vs `git show 26a5b4d572:<path>` (`logs/evidence-2.log`) | equal |
| 4b make patch | `git diff bb6b77b17a^ bb6b77b17a -- tests/src/gui/RowTableViewTest.cpp > logs/fix-5.patch` | 0 |
| 4b reverse helper | `git apply -R logs/fix-5.patch` | 0 |
| 4b rebuild without helper | `cmake --build build --target RowTableViewTest -j4 > logs/build-6-red.log 2>&1` | 0 |
| 4b RED | from `build/tests`: `ctest -R '^(RowTableViewTest\|Train51Portability)$' --output-on-failure > logs/test-6-red.log 2>&1` | **8** (Train51Portability failed) |
| 4b restore | `git apply logs/fix-5.patch` | 0 |
| 4b rebuild with helper | `cmake --build build --target RowTableViewTest -j4 > logs/build-7-green.log 2>&1` | 0 |
| 4b GREEN | from `build/tests`: `ctest -R '^(RowTableViewTest\|Train51Portability)$' --output-on-failure > logs/test-7-green.log 2>&1` | 0 (2/2 passed) |
| Qt 5 full TU | `moc-qt5` header + test, `c++ -std=c++20 $(pkg-config --cflags/--libs Qt5Test Qt5Widgets) -Iinclude`, offscreen run > `logs/test-4-qt5-tu.log` | 0 (6 passed) |
| gates | `python3 .../feature_check.py <worktree> > logs/gates-3.log 2>&1` | 0 (`RESULT: PASS`, all 8 rows) |
| pre-submit | `python3 .../submit_check.py <worktree> ci-a70284ef7d26941c-port > logs/submit-3.log 2>&1` | 0 (`RESULT: PASS - submit`) |

The RED output (`logs/test-6-red.log`) is the defect the guard catches when the helper is
reverted while the strengthened checker stays:

```
train51 portability check: row-qt6-fixed: expected compile success; exit 1:
... error: 'QAbstractItemDelegate* QAbstractItemView::itemDelegate(const QModelIndex&) const'
is deprecated: Use itemDelegateForIndex instead [-Werror=deprecated-declarations]
cc1plus: some warnings being treated as errors
PASS row-qt5-fixed: compiled
50% tests passed, 1 tests failed out of 2
833 - Train51Portability (Failed)
```

The GREEN checker run (`logs/check-5-green.log`) shows all four row probes, including both
required negative controls:

```
PASS row-qt5-fixed: compiled
PASS row-qt6-fixed: compiled
PASS row-qt5-original: failed as expected
PASS row-qt6-deprecated-original: failed as expected
```

## Completeness and collateral

The original failure had exactly two call sites; both now call the single helper
(`RowTableViewTest.cpp:64,67`). The helper's Qt 5 branch is the API the branch already used,
so the Qt 5 lane keeps the same effective delegate, and its Qt 6 branch is the API named by
the Qt 6 deprecation message. No product, project/save format, mixer limit, command, undo step
or audio-thread path changes; the diff is confined to two already-registered test files and a
registration comment. `RowTableViewTest`'s assertions are unchanged in meaning (the inserted
row's delegate equals the pre-existing row's).

Registration was already correct and remains so: `tests/fork-sources.txt:974` lists the
checker, and `tests/upstream-modifications.txt:33` lists the rewritten test with a matching
reason. The `fork-sources.txt` report comment was updated because it still described the old
unconditional spelling; the file still ends with a newline.

## Self-check

* **Regression fails with the product change reverted and passes restored.** With the helper
  hunk reversed (`git apply -R logs/fix-5.patch`, EXIT=0) and rebuilt (EXIT=0), the family
  exits 8: `Train51Portability` fails on the Qt 6 deprecation (`logs/test-6-red.log`).
  Restored (`git apply logs/fix-5.patch`, EXIT=0) and rebuilt (EXIT=0), it exits 0 2/2
  (`logs/test-7-green.log`). The same green checker run also passes the Qt 5 and Qt 6 fixed
  probes and both failing controls (`logs/check-5-green.log`). The proof manifest at
  `logs/proof.json` records this `regression-test` artifact with `red_exit` 8 and
  `green_exit` 0.
* **Deterministic.** The regression is a compile-only probe plus one synchronous QtTest. It
  derives the helper and assertions from the shipped source, injects exact Qt 5/Qt 6 flags via
  `pkg-config`, and mutates one exact source spelling per negative control. There is no clock,
  sleep, thread, random input or network.
* **At the cause and complete.** Both former call sites go through the one helper; the
  checker requires two `rowDelegate(view, ...)` calls and no direct `itemDelegate`, so neither
  assertion can bypass it. Both helper branches have a negative control, and the local blobs
  equal the accepted sibling `26a5b4d572` (`logs/evidence-2.log`).
* **No collateral damage.** Test-only change. No saved-data, limit, command, undo or audio
  path is touched. The Qt 5 run is 6 passed / 0 failed (`logs/test-4-qt5-tu.log`).
* **ALREADY-FIXED/FALSE-POSITIVE.** Not the verdict: the original Qt 5 compile error was
  already repaired by ancestor `f3b5426267` (ancestry EXIT=0), but the accepted version-guarded
  port was absent and the branch's own strengthened contract fails without it
  (`logs/test-6-red.log`), so this commit applies and pins the missing half.
* **Sibling commands.** This commit changes no command or control file: `git show --stat`
  lists only `tests/src/gui/RowTableViewTest.cpp`, `tests/train-51-portability-check.py`,
  `tests/fork-sources.txt` and this report. The `app.*` and `arrangement.*` commands the
  submit check lists come from the branch's merge base, not from this change; their schema,
  handlers and reversibility classes are untouched and unaffected.

## Gates

`feature_check.py` exited 0 (`logs/gates-1.log`):

```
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

## Other findings

None.
