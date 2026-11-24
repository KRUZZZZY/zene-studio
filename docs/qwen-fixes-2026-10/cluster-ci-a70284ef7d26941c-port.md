ALREADY-FIXED

# cluster-ci-a70284ef7d26941c-port: Port: CI regression, build / macos-x86_64

ci-a70284ef7d26941c-port: ALREADY-FIXED

## The original failure

The cluster is the hosted `macos-x86_64` build on train `050/m0-train-34` at
`31f559ab479dcd1b822545aae477222f58f32c0d` (run 43764792400, job
132967358962). The job log is
`/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/train-ci/31f559ab479dcd1b822545aae477222f58f32c0d/run-43764792400-job-132967358962.log`;
the fatal lines are 6998-7007:

```
tests/src/gui/RowTableViewTest.cpp:54:59: error: no member named 'itemDelegateForIndex' in 'lmms::gui::RowTableView'
tests/src/gui/RowTableViewTest.cpp:57:17: error: no member named 'itemDelegateForIndex' in 'lmms::gui::RowTableView'
2 errors generated.
make[2]: *** [tests/CMakeFiles/RowTableViewTest.dir/src/gui/RowTableViewTest.cpp.o] Error 1
```

The same two lines at that revision used
`view.itemDelegateForIndex(model.index(...))` (`git show
31f559ab:tests/src/gui/RowTableViewTest.cpp`, lines 54 and 57). The hosted job
builds against Qt 5.15 (`/usr/local/opt/qt@5`); `itemDelegateForIndex` is a Qt 6
addition. Qt 5.15 declares `QAbstractItemView::itemDelegate()` and
`itemDelegate(const QModelIndex&)` (`/usr/include/qt/QtWidgets/qabstractitemview.h:137,226`)
and has no `itemDelegateForIndex`. Qt 6.12 keeps the index-taking
`itemDelegate` as a deprecated inline forwarder and adds the virtual
`itemDelegateForIndex` (`/usr/include/qt6/QtWidgets/qabstractitemview.h:203-208`).
The Qt 5 spelling therefore existed only on Qt 6.

## Why this branch is already fixed

Commit `f3b5426267a4c253cb6c30cfa857554a574895ab` ("fix(train-sol): Fixed four
test compilation defects across seven hosted jobs ...") is an ancestor of HEAD
(`git merge-base --is-ancestor f3b5426267 HEAD` exited 0). Its repair is already
in this branch:

- `tests/src/gui/RowTableViewTest.cpp:54,57` now calls
  `view.itemDelegate(model.index(...))`, which Qt 5.15 and Qt 6 both accept.
  The two inserted-row delegate comparisons and their assertions are unchanged.
- `tests/train-51-portability-check.py:84-95` is the regression added with that
  repair. It compiles the source-derived assertions against Qt 5 and Qt 6, then
  replaces `itemDelegate(` with `itemDelegateForIndex(` and requires that old
  spelling to fail under Qt 5.
- `tests/CMakeLists.txt:6558-6564` registers it as CTest `Train51Portability`.
- The only remaining `itemDelegateForIndex` text in the tree is the checker's
  deliberate negative-control replacement at
  `tests/train-51-portability-check.py:93`; the product and test sources use
  the Qt 5/6-compatible spelling.

The repair report from that commit is
`docs/qwen-fixes-2026-10/sol-train-34-hosted-portability-51.md`.

## Test matrix

| path | coverage | result |
| --- | --- | --- |
| normal | fixed `itemDelegate(index)` compiles against Qt 5.15.19 and Qt 6.12.0 | PASS (`row-qt5-fixed`, `row-qt6-fixed`) |
| failure | old `itemDelegateForIndex` spelling must fail against Qt 5.15.19 | PASS as a negative control (`row-qt5-original: failed as expected`) |
| exhaustion | no runtime resource or capacity path; this is a source-level API spelling | not applicable |
| reconfiguration | no model/plugin/device reconfiguration path changes | not applicable |
| audio thread | no product or render code is touched; the change is confined to test sources | not applicable |
| supported platforms | Qt 5.15 and Qt 6 both compile the fixed assertions; the macOS x86_64 job is the Qt 5.15 case | PASS |

## Commands and EXIT codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/ci-a70284ef7d26941c-port.r2/logs`.

| step | command | EXIT |
| --- | --- | --- |
| build target | `cmake --build build --target RowTableViewTest -j4 > logs/build-1.log 2>&1` | 0 |
| run target and regression | from `build/tests`: `ctest -R '^(RowTableViewTest|Train51Portability)$' --output-on-failure > logs/test-1.log 2>&1` | 0 (2/2 passed) |
| raw portability checker | `TMPDIR=logs/tmp-check python3 tests/train-51-portability-check.py --source-root "$PWD" > logs/check-1.log 2>&1` | 0 |
| Qt versions and headers | `pkg-config --modversion Qt5Test Qt5Widgets Qt6Test Qt6Widgets` plus the Qt 5/6 header ranges, saved to `logs/qt-versions-1.log` | 0 |
| fix ancestry | `git merge-base --is-ancestor f3b5426267... HEAD` | 0 |
| failing revision ancestry | `git merge-base --is-ancestor 31f559ab... HEAD` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (`RESULT: PASS`, all 8 rows) |
| RED, old spelling restored | from `build/tests`: `ctest -R '^Train51Portability$' --output-on-failure > logs/test-2-red.log 2>&1` | 8 |
| RED, raw checker | `TMPDIR=logs/tmp-red python3 tests/train-51-portability-check.py --source-root "$PWD" > logs/check-2-red.log 2>&1` | 1 |
| restore committed source | `cp logs/rowtableview-fixed.cpp tests/src/gui/RowTableViewTest.cpp`; `cmp` against the backup; `git diff --exit-code -- tests/src/gui/RowTableViewTest.cpp` | 0; 0; 0 |
| GREEN rebuild | `cmake --build build --target RowTableViewTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN target and regression | from `build/tests`: `ctest -R '^(RowTableViewTest|Train51Portability)$' --output-on-failure > logs/test-3-green.log 2>&1` | 0 (2/2 passed) |
| GREEN, raw checker | `TMPDIR=logs/tmp-green2 python3 tests/train-51-portability-check.py --source-root "$PWD" > logs/check-4-green.log 2>&1` | 0 |

`logs/check-1.log` records the red/green controls:

```
PASS row-qt5-fixed: compiled
PASS row-qt6-fixed: compiled
PASS row-qt5-original: failed as expected
PASS midi-windows-fixed: compiled
PASS midi-windows-original: failed as expected
PASS sfz-windows-fixed: compiled
PASS sfz-windows-original: failed as expected
PASS touch-qualified-fixed: compiled
PASS touch-unqualified-original: failed as expected
PASS mixer-faders-qt5: compiled
PASS mixer-faders-qt6: compiled
```

The local Qt versions used by that checker are Qt 5.15.19 and Qt 6.12.0
(`logs/qt-versions-1.log`), and the Qt 5 header has no
`itemDelegateForIndex` declaration.

## Registration

This report is listed in `tests/fork-sources.txt`. No product code or test source
file was changed in this job; the only working-tree changes are this report and
its `tests/fork-sources.txt` entry. The fix itself came from commit
`f3b5426267`, which is already on the branch, so there is no new
`tests/upstream-modifications.txt` entry. `feature_check.py` passed all eight
gates (`logs/gates-1.log`).

## Self-check

- **The regression fails with the product change reverted and passes with it.**
  No product change was made in this job. I temporarily restored the failing
  revision's two `itemDelegateForIndex` calls in
  `tests/src/gui/RowTableViewTest.cpp` (the committed source is backed up at
  `logs/rowtableview-fixed.cpp`). With that old spelling,
  `ctest -R '^Train51Portability$'` exited 8 (`logs/test-2-red.log`) with
  `train51 portability check: RowTableViewTest no longer has both effective
  index-delegate assertions`, and the raw checker exited 1
  (`logs/check-2-red.log`). I restored the committed source (`cmp` exit 0,
  `git diff --exit-code` exit 0), rebuilt (exit 0), and reran: CTest exited 0
  with 2/2 passed (`logs/test-3-green.log`) and the raw checker exited 0
  (`logs/check-4-green.log`), including `PASS row-qt5-fixed: compiled` and
  `PASS row-qt5-original: failed as expected`. The hosted failing revision
  `31f559ab` is in this branch's history and its log is quoted above.
- **The test is deterministic.** It is a pure compile probe: `c++ -std=c++20`
  against `pkg-config` Qt 5.15 and Qt 6 headers, using a temporary directory.
  There is no wall clock, sleep, thread or runtime state. The Qt 5 rejection is
  the checker's explicit negative control, not timing-dependent.
- **The fix is at the cause and complete.** The original cause was the two
  `itemDelegateForIndex` calls in the test. The current source uses the
  Qt 5/6-compatible `itemDelegate(const QModelIndex&)` at
  `tests/src/gui/RowTableViewTest.cpp:54,57`; a tree search finds
  `itemDelegateForIndex` only in the checker's intentional replacement at
  `tests/train-51-portability-check.py:93`. The same `Train51Portability` run
  also exercises the three other hosted-test repairs from `f3b5426267`
  (`MidiOutTimingTest`, `SfzDistoBuffersTest`, `TouchLayoutTest`), and all
  pass.
- **No collateral damage.** The repair changes only test source and its
  registration; it does not touch product code, saved project data, limits,
  undo state or control commands. The two delegate assertions are retained
  verbatim. On Qt 6 the index-taking `itemDelegate` is deprecated but remains
  available; on Qt 5 it is the supported API.
- **ALREADY-FIXED evidence.** `tests/src/gui/RowTableViewTest.cpp:54,57` and
  `tests/train-51-portability-check.py:84-95`, both from commit
  `f3b5426267`, which is an ancestor of HEAD. The failing revision's source is
  quoted from `git show 31f559ab:tests/src/gui/RowTableViewTest.cpp`.
- **Sibling commands.** The pre-submit list (`app.about` ... `app.tasks`,
  `arrangement.fit_tracks`, `arrangement.get_state`) comes from the branch's
  diff against its base, which contains the train merges, not from this job.
  This job's commits change only this report and the `tests/fork-sources.txt`
  entry for it (`git diff --name-only 9913d36d53..HEAD` lists exactly those
  two paths). No control-command file was changed, so no sibling command is
  affected and the `ControlCommandsSnapshot` does not move.

## Other findings

- The Qt 6 build prints a deprecation warning for
  `QAbstractItemView::itemDelegate(const QModelIndex&)`
  (`/usr/include/qt6/QtWidgets/qabstractitemview.h:203-206`). That overload is
  still present and is the only spelling available in Qt 5.15, so keeping it
  is intentional for the supported Qt 5 build. It is not a warning-as-error in
  the affected target.
- One raw-checker invocation was made from `build/tests` with a
  worktree-relative script path and exited 2 (`can't open file
  .../build/tests/tests/train-51-portability-check.py`); it was a wrapper-path
  mistake, not a test result. The correctly rooted run is
  `logs/check-4-green.log`, exit 0. CTest runs the checker with the source root
  and was unaffected.
