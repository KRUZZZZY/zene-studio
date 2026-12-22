ALREADY-FIXED

# cluster ci-623e9e3a015cd5b1-port — hosted linux-x86_64 Qt 5 ambiguous `QStringList` assignment

The finding is the Qt 5 `build / linux-x86_64` stop on
`tests/src/core/ImportTrackIoTest.cpp:344`:

```
plan.documents = {UnparsableTrack, trackDocument(Lead)};
error: ambiguous overload for 'operator=' (operand types are 'QStringList'
       and '<brace-enclosed initializer list>')
```

The defect was already repaired on this port branch by commit `14e637c600`
(`git merge-base --is-ancestor 14e637c600 HEAD` → exit **0**), which changed the bare
braced assignment to three unambiguous operations. In this round the registered probe
`tests/Qt5QStringListAssignmentCheck.py` was extended (test-only change) with a
port-specific source assertion over `anUnparsableDocumentDoesNotShiftTheOthers()` and a
function-shaped self-test fixture pair.

## Code evidence

* `tests/src/core/ImportTrackIoTest.cpp:474` — `anUnparsableDocumentDoesNotShiftTheOthers()`.
* `tests/src/core/ImportTrackIoTest.cpp:477` — `plan.documents.clear();`, followed at
  lines 478–479 by `plan.documents.append(UnparsableTrack);` and
  `plan.documents.append(trackDocument(Lead));`. No braced-init-list reaches
  `QStringList::operator=`.
* `tests/src/core/ImportTrackIoTest.cpp:415` was the same `plan.documents.clear();` line
  at the round-2 commit `29ebb41077` (the requested code-reference); the train merge
  `e297a3cac9` shifted the function down to lines 474–489, so the current-tree
  code-reference is line 477 (both are recorded in `proof.json`).
* `git show 14e637c600 -- tests/src/core/ImportTrackIoTest.cpp` shows exactly
  `- plan.documents = {UnparsableTrack, trackDocument(Lead)};` becoming the
  `.clear()`/`.append()` form (exit **0**).
* `tests/Qt5QStringListAssignmentCheck.py` — the cluster-specific probe, registered as
  ctest `Qt5QStringListAssignmentCheck` at `tests/CMakeLists.txt:7909`, and listed in
  `tests/fork-sources.txt:994`. Its new port half checks
  `anUnparsableDocumentDoesNotShiftTheOthers()` for bare braced assignment to
  `plan.documents`, runs its function-shaped BAD/GOOD fixture pair on every host, and
  keeps the Qt 5 compiler probe of the real translation unit.
* `tests/Qt5QStringListBraceCheck.py`, `tests/Qt5QStringListAssignCheck.py`,
  `tests/Qt5QStringListSizeConstructorCheck.py` and `tests/Qt5QStringListSizeCheck.py`
  all passed in the ctest family below (6/6).

## Commands and exit codes

All commands ran in this worktree; every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/ci-623e9e3a015cd5b1-port.r3/logs/`.

| # | command | exit | log |
|---|---|---|---|
| 1 | `python3 tests/Qt5QStringListAssignmentCheck.py --root . --build-dir build` (branch code, green) | **0** | `probe-assignment-green-1.log` |
| 2 | `python3 tests/Qt5QStringListAssignmentCheck.py --self-test` | **0** | `probe-self-test-1.log` |
| 3 | historical bare-brace line temporarily restored, then `python3 tests/Qt5QStringListAssignmentCheck.py --root . --build-dir build` (red) | **1** | `probe-assignment-red-1.log` |
| 4 | branch code restored, then `python3 tests/Qt5QStringListAssignmentCheck.py --root . --build-dir build` (green) | **0** | `probe-assignment-green-2.log` |
| 5 | `cmake --build build --target ImportTrackIoTest -j4` | **0** | `build-import-1.log` |
| 6 | `cd build/tests && ctest -R 'Qt5QStringList\|ImportTrackIoTest' --output-on-failure` | **0** — 6/6 passed | `test-family-1.log` |
| 7 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — all eight rows PASS | `feature-check-1.log` |

Row 6 writes `\|` only because a literal `|` would split the Markdown table; the
executed regex used `|`.

The red run in step 3 exited **1** and reported:

```
port fixtures: bare-brace function rejected, clear/append function accepted
tests/src/core/ImportTrackIoTest.cpp: anUnparsableDocumentDoesNotShiftTheOthers() assigns plan.documents a bare braced-init-list: plan.documents = {UnparsableTrack, trackDocument(Lead)};
FAIL: a QStringList takes a braced-init-list, which Qt 5.15 finds ambiguous; assign an explicit QStringList temporary
```

The temporary red change was not committed (`git diff -- tests/src/core/ImportTrackIoTest.cpp`
was empty after restoring), and only the test probe and this report are changed by this
unit's commit.

## Test matrix

| path | coverage | result |
|---|---|---|
| normal build | `ImportTrackIoTest` builds | exit **0** (`build-import-1.log`) |
| failure | historical ambiguous spelling restored | port source assertion exit **1** (`probe-assignment-red-1.log`) |
| fixed | branch spelling (`clear()` + `append()`) | probe exit **0**, 6/6 ctest family (`probe-assignment-green-2.log`, `test-family-1.log`) |
| self-test | function-shaped BAD fixture rejected, clear/append GOOD fixture accepted; Qt 5 BAD/GOOD compiler fixtures | exit **0** (`probe-self-test-1.log`) |
| source scan | every first-party C/C++ file for bare `QStringList` brace assignment (ctest family) | 6/6 passed (`test-family-1.log`) |
| reconfiguration | no new file, header, command or saved-data format | not applicable; test-only change |
| audio thread | no runtime code touched; the probe is a Python source/compile check | not applicable |
| platform | Qt 5.15 development tree found by pkg-config; Qt 5 rejects BAD and accepts GOOD compiler fixtures; the port source assertion runs even without Qt 5 | active, exit **0** (`probe-assignment-green-1.log`) |

## Self-check

* **Regression test fails without the fix and passes with it.** With the historical
  bare-brace assignment temporarily restored, the probe exited **1**
  (`probe-assignment-red-1.log`); after restoring the branch spelling, the same probe
  exited **0** (`probe-assignment-green-2.log`). No product change was made in this round
  because the fix is already in the branch at `14e637c600` (ancestor exit **0**).
* **Deterministic.** The probe compiles fixed BAD/GOOD fixtures, checks fixed source
  snippets with a brace-balanced parser, and compiles one fixed translation unit from the
  recorded `compile_commands.json`; there are no sleeps, wall-clock reads or concurrent
  state. The only external inputs are pkg-config's Qt 5 flags and the generated Qt 5 moc
  output.
* **Cause and siblings.** `git show 14e637c600` shows the exact ambiguous line replaced;
  the Qt5QStringList ctest family and source-scan probes cover all first-party C/C++ files,
  and the only `TrackPlan::documents` construction sites now use `append()` or `= {0}` on
  an integer vector, not a `QStringList` brace assignment.
* **No collateral damage.** This round changes only the probe and this report. The
  consolidated commit changes a test's list construction to the same contents, so
  save/load, render, undo and control behaviour are unchanged; no limit or check was
  added.
* **ALREADY-FIXED proof.** Current code: `tests/src/core/ImportTrackIoTest.cpp:477`; the
  requested round-2 reference `tests/src/core/ImportTrackIoTest.cpp:415` is retained in
  `proof.json` with the line-shift note; history: commit `14e637c600` is an ancestor of
  `HEAD` (exit **0**).
* **Sibling commands.** This unit's commit adds only the probe extension and this report;
  no command file, command registration or `ControlCommandsSnapshot` entry was added or
  changed by this fix. The command-file changes in the branch-wide `FIX-BASE..HEAD` range
  are pre-existing train history, not part of this unit, so the listed `app.*`/
  `arrangement.*` siblings cannot be affected.

## Other findings

The link step prints `hwloc/linux: failed to find sysfs cpu topology directory` in
this container. It is a pre-existing environment warning; the build still exits **0**
and it is unrelated to this cluster.
