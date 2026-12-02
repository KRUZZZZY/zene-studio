FIXED

# cluster-ci-a70284ef7d26941c-port: Port: CI regression, build / macos-x86_64

ci-a70284ef7d26941c-port: FIXED

## The defect and the fix on this branch

The hosted `macos-x86_64` job failed in **Build**: `tests/src/gui/RowTableViewTest.cpp`
called `QAbstractItemView::itemDelegateForIndex`, which Qt 6 introduced and Qt 5.15 does
not have. The accepted sibling (`ci-1755c410599471fe-port`, commit `26a5b4d572`) repairs it
with a version guard; this branch carries that port in `bb6b77b17a`:

* `tests/src/gui/RowTableViewTest.cpp:33-40` — `rowDelegate()`: `QT_VERSION >= 6` returns
  `view.itemDelegateForIndex(index)`, Qt 5 returns `view.itemDelegate(index)`.
* `tests/src/gui/RowTableViewTest.cpp:64,67` — both inserted-row assertions route through it.
* `tests/train-51-portability-check.py:114-136` — `row_probe()` extracts the helper and the
  shipped assertions, compiles them with `-Werror=deprecated-declarations` against Qt 5 and
  Qt 6, requires exactly two `rowDelegate(view, ...)` calls and no direct `itemDelegate`
  (`:91-96`), and keeps both negative controls: the Qt 5 branch spelled
  `itemDelegateForIndex` must fail on Qt 5 (`:128-129`), and the Qt 6 branch spelled
  `itemDelegate(index)` must fail on Qt 6 with a `deprecated` diagnostic (`:133-135`).

Round 5 changes no product and no test source, as the send-back required. It re-establishes
the proof from a rebuilt tree, commits a reproducible red control into the repository, and
commits the proof manifest that names both artifacts.

Local files are blob-identical to the accepted sibling (`logs/evidence-1.log`): test
`a3c5a749219a8732c98681e0da04e09311d2d30b` and checker
`90d29c1fd39aba86549f34597917622663ea5b31` equal to the same paths in `26a5b4d572`.

## This round's new commits

* `tests/row-delegate-prefix-control.py` — the committed red control. It materialises
  `git show bb6b77b17a^:tests/src/gui/RowTableViewTest.cpp` into a scratch source root (the
  other four sources the checker reads come from HEAD), runs the HEAD checker there, and
  exits 1 when the checker rejects the pre-port source, 2 when it accepts it (which would
  mean the regression proves nothing). It never touches the worktree, and unlike the old
  `git apply -R` recipe it does not depend on a patch being currently applied.
* `docs/qwen-fixes-2026-10/cluster-ci-a70284ef7d26941c-port.proof.json` — the proof manifest,
  in the repository rather than only in a run directory.
* This report.

## Test matrix

| path | coverage | evidence |
| --- | --- | --- |
| normal, Qt 6 build and run | the changed test file rebuilds and its assertions pass | `logs/build-1.log` EXIT=0; `logs/test-1-rowviewtable.log` EXIT=0 |
| normal, Qt 5 compile | the shipped helper and assertions compile against Qt 5.15.19 with `-Werror=deprecated-declarations` | `logs/test-4-checker-green.log`: `PASS row-qt5-fixed: compiled` |
| failure, Qt 5 spelling | Qt 5 branch spelled `itemDelegateForIndex` must fail on Qt 5 | `logs/test-4-checker-green.log`: `PASS row-qt5-original: failed as expected` |
| failure, Qt 6 spelling | Qt 6 branch spelled `itemDelegate(index)` must fail on Qt 6 with a `deprecated` diagnostic | `logs/test-4-checker-green.log`: `PASS row-qt6-deprecated-original: failed as expected` |
| pre-port source (red) | the whole checker against `bb6b77b17a^`'s test source | `logs/control-1-red.log` EXIT=1 |
| exhaustion | not applicable: compile-time `QT_VERSION` selection, no runtime capacity path | - |
| reconfiguration | not applicable: no model, plugin or device reconfiguration path changes | - |
| audio thread | not applicable: test sources and a compiler probe only; no render, play, mixer or period path is touched | `git diff --name-only 9913d36d53..HEAD` lists only test, doc and manifest files |
| supported platforms | helper uses only `QT_VERSION_CHECK`, `QModelIndex`, `QAbstractItemDelegate`; proved against Qt 5.15.19 and Qt 6.12.0 | `logs/test-4-checker-green.log`, `logs/prereq-1.log` |

## Commands and EXIT codes (copied from the logs)

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/ci-a70284ef7d26941c-port.r5/logs/`.

| step | command | EXIT |
| --- | --- | ---: |
| rebuild the changed test | `cmake --build build --target RowTableViewTest -j4 > logs/build-1.log 2>&1` | 0 |
| changed test file | from `build/tests`: `ctest -R '^RowTableViewTest$' --output-on-failure > logs/test-1-rowviewtable.log 2>&1` | 0 |
| regression test, green | from `build/tests`: `ctest -R '^Train51Portability$' --output-on-failure > logs/test-2-train51.log 2>&1` | 0 |
| both together | from `build/tests`: `ctest -R '^(RowTableViewTest\|Train51Portability)$' --output-on-failure > logs/test-3-family.log 2>&1` | 0 (2/2) |
| checker, green | `TMPDIR=logs/tmp-green python3 tests/train-51-portability-check.py --source-root "$PWD" > logs/test-4-checker-green.log 2>&1` | 0 (12 probes) |
| checker, red control | `TMPDIR=logs/tmp-red python3 tests/row-delegate-prefix-control.py > logs/control-1-red.log 2>&1` | 1 |
| sibling blob equality | `git hash-object` vs `git rev-parse 26a5b4d572:<path>` > `logs/evidence-1.log` | 0, equal |
| branch file list | `git diff --name-only 9913d36d53..HEAD` | 0 |

The RED output (`logs/control-1-red.log`) is the defect exactly: the pre-port source uses the
deprecated spelling and the checker's Qt 6 probe rejects it.

```
RED as expected: tests/train-51-portability-check.py rejected bb6b77b17a^'s RowTableViewTest.cpp (checker exit 1)
train51 portability check: row-qt6-fixed: expected compile success; exit 1:
  ... error: 'QAbstractItemDelegate* QAbstractItemView::itemDelegate(const QModelIndex&) const'
  is deprecated: Use itemDelegateForIndex instead [-Werror=deprecated-declarations]
cc1plus: some warnings being treated as errors
```

The GREEN checker run (`logs/test-4-checker-green.log`, EXIT=0) shows all four row probes,
including both required negative controls:

```
PASS row-qt5-fixed: compiled
PASS row-qt6-fixed: compiled
PASS row-qt5-original: failed as expected
PASS row-qt6-deprecated-original: failed as expected
```

## Proof manifest

`docs/qwen-fixes-2026-10/cluster-ci-a70284ef7d26941c-port.proof.json` is committed with this
round. It names the commit that carries the control and this report (only the manifest file
itself is committed after it) and holds two artifacts:

* `test` — `tests/src/gui/RowTableViewTest.cpp`, changed by this branch (confirmed by
  `git diff --name-only 9913d36d53..HEAD`), `green_command` the `ctest -R '^RowTableViewTest$'`
  run above, `green_exit` 0.
* `regression-test` — `tests/train-51-portability-check.py`, `red_command` the committed
  control (`red_exit` 1, the checker's own failure code against the pre-port source;
  CTest's aggregate code for the same failing test was 8), `green_command` the checker
  against the worktree (`green_exit` 0).

The same JSON is also written to `logs/proof.json` for the run ledger.

## Completeness and collateral

The original failure had exactly two call sites; both now call the single helper
(`RowTableViewTest.cpp:64,67`). The helper's Qt 5 branch is the API the branch already used,
so the Qt 5 lane keeps the same effective delegate, and its Qt 6 branch is the API named by
the Qt 6 deprecation message. No product, project/save format, mixer limit, command, undo step
or audio-thread path changes: the diff is confined to test, registration and report files
(`git diff --name-only 9913d36d53..HEAD`).

Registration: `tests/fork-sources.txt` lists the checker, the committed control, this report
and the manifest; the modified inherited test stays registered in
`tests/upstream-modifications.txt:33` with its reason. The file ends with a newline, the gate
reports `0 stale entry(ies)`, and `bash tests/fork-sources-gate.sh` exits 0
(`logs/gate-fork-sources-1.log`).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`,
EXIT=0 (`logs/gates-1.log`):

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

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
ci-a70284ef7d26941c-port`, EXIT=0 (`logs/submit-1.log`):

```
PASS  commits on the branch
PASS  working tree clean
PASS  report docs/qwen-fixes-2026-10/cluster-ci-a70284ef7d26941c-port.md
PASS  tests added or changed - tests/row-delegate-prefix-control.py,
      tests/src/gui/RowTableViewTest.cpp, tests/train-51-portability-check.py
PASS  gates (feature_check.py)
RESULT: PASS - submit
```

Both artifact kinds the send-back asked for are now in the repository, at
`docs/qwen-fixes-2026-10/cluster-ci-a70284ef7d26941c-port.proof.json`: `test` for
`tests/src/gui/RowTableViewTest.cpp` (green_exit 0) and `regression-test` for
`tests/train-51-portability-check.py` (red_exit 1 from the committed control, green_exit 0).

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** The committed control materialises `bb6b77b17a^`'s `RowTableViewTest.cpp` (no
  helper, direct deprecated call) into a scratch source root and runs the HEAD checker there:
  EXIT=1 (`logs/control-1-red.log`), failing on
  `-Werror=deprecated-declarations`. With the branch's source the same checker exits 0
  (`logs/test-4-checker-green.log`) and CTest `Train51Portability` exits 0
  (`logs/test-2-train51.log`). The changed test file itself builds and passes
  (`logs/build-1.log` EXIT=0, `logs/test-1-rowviewtable.log` EXIT=0).
* **The test is deterministic.** No clock, sleep, thread, random input or network: the row
  probe is a compile of the shipped source with exact `pkg-config` Qt 5/Qt 6 flags and
  `-Werror=deprecated-declarations`, plus one exact string mutation per negative control. The
  control reads blobs from git (`git show <rev>:<path>`), so it depends only on committed
  content, and it writes into `$TMPDIR` and removes it.
* **The fix is at the cause and complete.** Both former call sites go through the one helper
  (`RowTableViewTest.cpp:64,67`); the checker requires two `rowDelegate(view, ...)` calls and
  no direct `itemDelegate` in the assertions (`train-51-portability-check.py:91-96`), so
  neither assertion can bypass it; both helper branches keep a negative control
  (`:128-129`, `:133-135`). The two files are blob-identical to the accepted sibling
  `26a5b4d572` (`logs/evidence-1.log`). No sibling caller exists: the helper is static and
  file-local.
* **No collateral damage.** Test-only change: no saved data, limit, check, command, undo or
  audio path is touched (`git diff --name-only 9913d36d53..HEAD`). The Qt 5 lane still gets
  the same effective delegate call it had.
* **ALREADY-FIXED / FALSE-POSITIVE.** Not the verdict. The original Qt 5 compile error was
  repaired by ancestor `f3b5426267`, but the branch lacked the accepted version-guarded port,
  which `bb6b77b17a` applies; the checker fails without it (`logs/control-1-red.log` EXIT=1).
* **Sibling commands.** This change touches no command or control file, so no `app.*`,
  `arrangement.*` or other command sibling is affected; their schemas, handlers and
  reversibility classes are unchanged.

## Other findings

None.
