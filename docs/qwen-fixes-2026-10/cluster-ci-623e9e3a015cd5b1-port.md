ALREADY-FIXED

# cluster ci-623e9e3a015cd5b1-port — hosted linux-x86_64 Qt 5 ambiguous `QStringList` assignment

The finding is the Qt 5 `build / linux-x86_64` stop on
`tests/src/core/ImportTrackIoTest.cpp:344`:

```
plan.documents = {UnparsableTrack, trackDocument(Lead)};
error: ambiguous overload for 'operator=' (operand types are 'QStringList'
       and '<brace-enclosed initializer list>')
```

That defect is already repaired on this port branch. The consolidated portability
commit `14e637c600` (`git merge-base --is-ancestor 14e637c600 HEAD` → exit **0**)
replaced the bare braced assignment with three unambiguous operations. The current
tree has no bare braced assignment to a `QStringList`, and the existing Qt 5
regression probe compiles the real translation unit against Qt 5 and passes.

## Code evidence

* `tests/src/core/ImportTrackIoTest.cpp:412` — `anUnparsableDocumentDoesNotShiftTheOthers()`.
* `tests/src/core/ImportTrackIoTest.cpp:415` — the historical assignment is now
  `plan.documents.clear(); plan.documents.append(UnparsableTrack);` and the next line
  appends `trackDocument(Lead)`. No braced-init-list reaches `QStringList::operator=`.
* `git show 14e637c600 -- tests/src/core/ImportTrackIoTest.cpp` (log `lineage-1.log`)
  shows exactly `- plan.documents = {UnparsableTrack, trackDocument(Lead)};` becoming
  the `.append()` form; exit **0**.
* `tests/Qt5QStringListAssignmentCheck.py:4` — the cluster-specific probe; registered as
  `Qt5QStringListAssignmentCheck` in `tests/CMakeLists.txt:6594`.
* `tests/Qt5QStringListBraceCheck.py` and `tests/Qt5QStringListAssignCheck.py` also pass
  their whole first-party source scans, so the defect is absent beyond this one site.

## Commands and exit codes

All commands ran in this worktree; every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/ci-623e9e3a015cd5b1-port.r2/logs/`.

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target zene -j4` | **0** | `build-1.log` |
| 2 | `python3 tests/Qt5QStringListAssignmentCheck.py --root . --build-dir build` | **0** (Qt 5 probe active, TU compiles) | `probe-assignment-1.log` |
| 3 | `python3 tests/Qt5QStringListBraceCheck.py --root .` | **0** (no bare `QStringList` brace assignment) | `probe-brace-1.log` |
| 4 | `python3 tests/Qt5QStringListAssignCheck.py --root . --build-dir build` | **0** | `probe-assign-1.log` |
| 5 | `cmake --build build --target ImportTrackIoTest -j4` | **0** | `build-import-2.log` |
| 6 | `cd build/tests && ctest -R 'Qt5QStringList\|^ImportTrackIoTest$' --output-on-failure` | **0** — 5/5 passed | `test-family-1.log` |
| 7 | temporary restore of the historical line + `cmake --build build --target ImportTrackIoTest -j4` | **0** (Qt 6 accepts the bad spelling) | `build-red-3.log` |
| 8 | `cd build/tests && ctest -R '^Qt5QStringListAssignmentCheck$' --output-on-failure` with that line restored | **8** — probe red | `test-red-2.log` |
| 9 | revert via the inverse patch + `cmake --build build --target ImportTrackIoTest -j4` | **0** | `build-green-4.log` |
| 10 | `cd build/tests && ctest -R 'Qt5QStringList\|^ImportTrackIoTest$' --output-on-failure` restored | **0** — 5/5 passed | `test-green-3.log` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — all eight rows PASS | `feature-check-1.log`, `feature-check-2.log` |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> ci-623e9e3a015cd5b1-port` | **0** — `RESULT: PASS - submit` | `submit-check-1.log`, `submit-check-2.log` |

Rows 6 and 10 write `\|` only because a literal `|` would split the Markdown table; the
executed regex used `|`.

The red run in step 8 produced the hosted diagnostic verbatim:

```
tests/src/core/ImportTrackIoTest.cpp:415:71: error: ambiguous overload for
'operator=' (operand types are 'QStringList' and '<brace-enclosed initializer list>')
```

The temporary red change was not committed (`git status --short` clean afterwards).

## Test matrix

| path | coverage | result |
|---|---|---|
| normal build | Qt 6 `zene` and `ImportTrackIoTest` build | exit **0** (`build-1.log`, `build-import-2.log`) |
| failure | historical ambiguous spelling restored | Qt 5 probe exit **8** (`test-red-2.log`) |
| fixed | branch spelling (`clear()` + `append()`) | Qt 5 probe and `ImportTrackIoTest` exit **0** (`test-green-3.log`) |
| source scan | every first-party C/C++ file for a bare `QStringList` brace assignment | exit **0** (`probe-brace-1.log`, `probe-assign-1.log`) |
| reconfiguration | no new file, header, command or saved-data format | not applicable; no product change in this unit |
| audio thread | no runtime code touched; the probe is a Python compile check | not applicable |
| platform | Qt 5.15 development tree found by pkg-config; the probe rejects the BAD fixture and accepts the GOOD one | active, exit **0** (`probe-assignment-1.log`) |

## Self-check

* **Regression test fails without the fix and passes with it.** With the historical
  assignment restored, `ctest -R '^Qt5QStringListAssignmentCheck$'` exited **8**
  (`test-red-2.log`); after restoring the branch spelling, the same probe and the
  `ImportTrackIoTest` family exited **0** (`test-green-3.log`). No new product change
  was made because the fix is already in the branch at `14e637c600`.
* **Deterministic.** The probe compiles a fixed BAD/GOOD fixture pair and one fixed
  translation unit from the recorded `compile_commands.json`; there are no sleeps,
  wall-clock reads or concurrent state. The only inputs are pkg-config's Qt 5 flags
  and the generated Qt 5 moc output.
* **Cause and siblings.** `git show 14e637c600` shows the exact ambiguous line replaced;
  the two source-scan probes cover all first-party C/C++ files, and the only
  `TrackPlan::documents` construction sites now use `append()` or `= {0}` on an integer
  vector, not a `QStringList` brace assignment.
* **No collateral damage.** This unit adds only this report. The consolidated commit
  changes a test's list construction to the same contents, so save/load, render,
  undo and control behaviour are unchanged; no limit or check was added.
* **ALREADY-FIXED proof.** Current code: `tests/src/core/ImportTrackIoTest.cpp:415`;
  history: commit `14e637c600` is an ancestor of `HEAD` (exit **0**, `lineage-1.log`).
* **Sibling commands.** This unit's own commit adds only this report
  (`git show --stat dfcc8de15`); no command file, command registration or
  `ControlCommandsSnapshot` entry was added or changed by this fix. The command-file
  changes in the branch-wide `FIX-BASE..HEAD` range are pre-existing train history, not
  part of this unit, so the listed `app.*`/`arrangement.*` siblings cannot be affected.

## Other findings

The link step prints `hwloc/linux: failed to find sysfs cpu topology directory` in
this container. It is a pre-existing environment warning; the build still exits **0**
and it is unrelated to this cluster.
