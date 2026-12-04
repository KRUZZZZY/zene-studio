FIXED

# cluster new-p17-154 (BUG 13) — a missing routing reference render made the equivalence test pass

## The finding

`tests/src/core/RoutingGraphLiveTest.cpp`, the equivalence slot
`rendersLikeTheCommittedReference()`: when the committed reference render
(`tests/reference/routing-graph-live-render.raw`) was absent, the slot printed
`ROUTING_GRAPH_EVIDENCE reference MISSING ... (bootstrap capture)`, called
`QWARN` and **returned before the byte comparison**. The slot then reported
`PASS`, so a reference left out of the tree — or a wrong path in the build
configuration — turned the equivalence proof into a no-op.

Verdict: **REAL**. Code evidence at the base commit `8e48d6bd35`:

```
tests/src/core/RoutingGraphLiveTest.cpp:274  const QString refPath = QString::fromUtf8(ROUTING_GRAPH_LIVE_REFERENCE_FILE);
tests/src/core/RoutingGraphLiveTest.cpp:275  if (!QFile::exists(refPath))
tests/src/core/RoutingGraphLiveTest.cpp:281      "ROUTING_GRAPH_EVIDENCE reference MISSING at %s (bootstrap capture)\n",
tests/src/core/RoutingGraphLiveTest.cpp:285      QWARN("reference render missing - bootstrap capture mode");
tests/src/core/RoutingGraphLiveTest.cpp:286      return;          // <- PASS, no comparison
```

(`git show 8e48d6bd35:tests/src/core/RoutingGraphLiveTest.cpp` — the lines above;
the working tree now has the guard at line 295.)

The intended contract is the one the file's own header states: equivalence is
proven by the byte comparison against the reference
(`tests/src/core/RoutingGraphLiveTest.cpp:25-31`), and
`docs/ROUTING-GRAPH-LIVE.md:99-110` publishes that comparison as the proof. A
run that cannot read the reference has not made that comparison.

## Reproduction (pre-fix binary, this session)

The fix was reverted with the patch below, rebuilt, and the committed asset was
moved aside for the duration of one run:

```
mv tests/reference/routing-graph-live-render.raw <log dir>/hold-routing-graph-live-render.raw
cd build/tests && QT_QPA_PLATFORM=offscreen ./RoutingGraphLiveTest > <log dir>/test-4b-prefix-repro.log 2>&1   -> RUN_EXIT=0
mv <log dir>/hold-routing-graph-live-render.raw tests/reference/routing-graph-live-render.raw                   -> restored (32768 bytes)
```

`test-4b-prefix-repro.log`:

```
ROUTING_GRAPH_EVIDENCE render bytes=32768 sha256=323109a4fef596076154f5fa2be851ab5349182693fb48519cfb2ce1b26d9cb7
ROUTING_GRAPH_EVIDENCE reference MISSING at .../tests/reference/routing-graph-live-render.raw (bootstrap capture)
WARNING: RoutingGraphLiveTest::rendersLikeTheCommittedReference() reference render missing - bootstrap capture mode
   Loc: [../../tests/src/core/RoutingGraphLiveTest.cpp(284)]
PASS   : RoutingGraphLiveTest::rendersLikeTheCommittedReference()
...
RUN_EXIT=0
```

The run passed while comparing nothing. That is the defect.

## The fix

`tests/src/core/RoutingGraphLiveTest.cpp` (inherited file, ledger entry added to
`tests/upstream-modifications.txt`):

* the missing-reference branch is now an assertion, so an absent asset **fails**
  the slot and names the path it could not read plus the explicit capture route:

  ```
  QVERIFY2(QFile::exists(refPath),
      qPrintable(QStringLiteral("the committed reference render is missing: %1 - the "
          "equivalence claim cannot be checked without it; capture it with "
          "LMMS_ROUTING_GRAPH_RENDER_OUT=<path> and commit the file").arg(refPath)));
  ```

* capturing a reference stays an explicit act and never disables the comparison:
  run with `LMMS_ROUTING_GRAPH_RENDER_OUT=<path>` (the write that already
  existed at `RoutingGraphLiveTest.cpp:276-283`), then commit that file. There
  is no environment variable that turns the comparison off — an opt-in "capture
  mode" that still reports PASS would have kept the same hole.
* `referencePath()` reads `LMMS_ROUTING_GRAPH_REFERENCE_FILE` when it is set, so
  a run can point the comparison at a different file. That seam only *chooses*
  the file; it cannot make an absent reference pass.

The patch in step 4b is `git diff -- tests/src/core/RoutingGraphLiveTest.cpp`:
no `src/` file is involved because the defect is in the equivalence test itself,
and that file is the whole of the behaviour the guard protects (the patch was
compared byte-for-byte with the staged commit, `cmp` exit 0).

`tests/src/core/RoutingGraphLiveReferenceGuardTest.cpp` (new, 170 lines) is the
regression test. It re-runs the live test binary's guarded slot as a child
(precedent: `tests/src/gui/TrackGripContrastTest.cpp:574-616` does the same) and
requires:

* `theCommittedReferenceIsCompared()` — control: with the committed asset the
  child PASSes and prints `PASS   : RoutingGraphLiveTest::rendersLikeTheCommittedReference()`,
  so a "fix" that merely broke the equivalence test cannot satisfy the guard;
* `missingReferenceFailsTheRun()` — the child is given a path in a
  `QTemporaryDir` that holds no reference; it must print no PASS line, must exit
  non-zero, and must name that path.

Registration: `tests/CMakeLists.txt` (target list entry, compile definitions
`ROUTING_GRAPH_LIVE_TEST_BINARY="$<TARGET_FILE:RoutingGraphLiveTest>"` plus
`add_dependencies`, `ENVIRONMENT QT_QPA_PLATFORM=offscreen`, `TIMEOUT 300`),
`tests/all-sources.txt` and `tests/fork-sources.txt` (new file, sorted place),
`tests/upstream-modifications.txt` (the changed inherited test, with the reason).

## Commands and exit codes

### The RED proof reverses the behaviour only, not the seam (round 2)

Round 1's red run reversed the whole product hunk, `referencePath()` included -
the very seam the guard uses to name the reference. The child then fell back to
the committed asset, so that log showed `reference bytes=32768` and `PASS` and
did **not** demonstrate a missing reference. That was the reviewer's point and
it is correct; the round-1 red log is superseded and kept only as history.

The proof below reverses only the missing-reference behaviour: `referencePath()`
and its `LMMS_ROUTING_GRAPH_REFERENCE_FILE` lookup stay exactly as they are, and
the assertion is set back to the pre-fix warn-and-return.
`fix-behaviour-only.patch` (in the r2 log folder) is that hunk alone; its
unchanged context line is `const QString refPath = referencePath();`, which is
what keeps the seam in place.

Logs: `~/.config/kads/zene/state/runs/new-p17-154.r2/logs`.

| # | command | log | exit |
| --- | --- | --- | --- |
| 1 | `git diff -- tests/src/core/RoutingGraphLiveTest.cpp > <r2 log dir>/fix-behaviour-only.patch` (behaviour-only reversal, seam preserved) | `fix-behaviour-only.patch` | 0 |
| 2 | `cmake --build build --target RoutingGraphLiveTest RoutingGraphLiveReferenceGuardTest -j4` (RED build) | `build-1-red-behaviour-only.log` | 0 |
| 3 | `cd build/tests && ctest -R RoutingGraphLiveReferenceGuardTest --output-on-failure` (**RED**) | `test-1-red.log` | **8** (1/1 failed) |
| 4 | `git apply -R <r2 log dir>/fix-behaviour-only.patch` (restore the fix) | — | 0 |
| 5 | `cmake --build build --target RoutingGraphLiveTest RoutingGraphLiveReferenceGuardTest -j4` | `build-2-green-restored.log` | 0 |
| 6 | `cd build/tests && ctest -R "RoutingGraph" --output-on-failure` (**GREEN**) | `test-2-green.log` | 0 (4/4 passed) |

RED, verbatim from `test-1-red.log` - the child reads the **injected** path,
reports it missing, and still passes:

```
FAIL!  : RoutingGraphLiveReferenceGuardTest::missingReferenceFailsTheRun() '!run.output.contains(QString::fromLatin1(kPassLine))' returned FALSE. (the equivalence slot passed with no reference at /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-154.r2/tmp/RoutingGraphLiveReferenceGuardTest-YJadZl/routing-graph-live-render.raw, so it compared nothing: ...
ROUTING_GRAPH_EVIDENCE render bytes=32768 sha256=323109a4fef596076154f5fa2be851ab5349182693fb48519cfb2ce1b26d9cb7
ROUTING_GRAPH_EVIDENCE reference MISSING at /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-154.r2/tmp/RoutingGraphLiveReferenceGuardTest-YJadZl/routing-graph-live-render.raw (bootstrap capture)
WARNING: RoutingGraphLiveTest::rendersLikeTheCommittedReference() reference render missing - bootstrap capture mode
   Loc: [../../tests/src/core/RoutingGraphLiveTest.cpp(292)]
PASS   : RoutingGraphLiveTest::rendersLikeTheCommittedReference()
...
0% tests passed, 1 tests failed out of 1
```

The `MISSING` line names the same `…/RoutingGraphLiveReferenceGuardTest-YJadZl/`
path the guard injected, so the child did not read the committed asset: the seam
is intact and only the behaviour was reversed. That is exactly the defect - a
run with no reference at the configured path passes.

GREEN, `test-2-green.log`: `100% tests passed out of 4` (`RoutingGraphLiveTest`,
`RoutingGraphLiveReferenceGuardTest`, `RoutingGraphScheduleTest`,
`RoutingGraphTest`), ctest EXIT=0.

### Round 1 (logs in `~/.config/kads/zene/state/runs/new-p17-154.r1/logs`)

| # | command | log | exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target RoutingGraphLiveTest RoutingGraphScheduleTest -j4` | `build-1.log` | 0 |
| 2 | `cmake --build build --target RoutingGraphLiveReferenceGuardTest RoutingGraphLiveTest -j4` | `build-2.log` | 0 |
| 3 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./RoutingGraphLiveReferenceGuardTest` | `test-2-guard-direct.log` | 0 (4 passed, 0 failed) |
| 4 | `cmake --build build --target RoutingGraphTest -j4` | `build-3.log` | 0 |
| 5 | `cd build/tests && ctest -R "RoutingGraph" --output-on-failure` (GREEN, fix in tree) | `test-3.log` | 0 (4/4 passed) |
| 6 | `mv` the reference aside, run `./RoutingGraphLiveTest`, `mv` it back (reproduction of the defect on the pre-fix binary) | `test-4b-prefix-repro.log` | 0 (the defect: PASS, no comparison) |
| 7 | `cd build/tests && ctest -R RoutingGraphLiveReferenceGuardTest --output-on-failure` (first red attempt, whole hunk reversed) | `test-4-red.log` | 8 - **superseded**, see above |
| 8 | `cd build/tests && ctest -R "RoutingGraph" --output-on-failure` (GREEN after restoring the whole hunk) | `test-5-green.log` | 0 (4/4 passed) |
| 9 | `python3 …/qwen/feature_check.py <worktree>` (new file untracked) | `feature-check-1.log` | 1 (fork-sources, all-sources-reproduce: the recipe derives tracked paths, and the new file was not yet staged) |
| 10 | `python3 …/qwen/feature_check.py <worktree>` after staging | `feature-check-2.log` | 0 (all eight rows PASS) |

Round 1 reproduction, `test-4b-prefix-repro.log`: with
`tests/reference/routing-graph-live-render.raw` moved aside and the pre-fix
binary in place, the slot printed `reference MISSING ... (bootstrap capture)`,
`WARNING`, `PASS` and the run exited 0 (`RUN_EXIT=0`).

## Gate table (round 2: `~/.config/kads/zene/state/runs/new-p17-154.r2/logs/feature-check-1.log`, EXIT=0;
round 1's staged run is `feature-check-2.log` in its own log folder and printed the same eight rows)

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

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Behaviour-only reversal (the seam stays): `fix-behaviour-only.patch`
(EXIT 0) → `build-1-red-behaviour-only.log` EXIT=0 → `ctest -R
RoutingGraphLiveReferenceGuardTest` EXIT=**8**, `test-1-red.log`:
`missingReferenceFailsTheRun` FAILED because the child, given the guard's
`QTemporaryDir` path, printed `reference MISSING at <that path> (bootstrap
capture)` and then `PASS   : RoutingGraphLiveTest::rendersLikeTheCommittedReference()`.
Restored: `git apply -R fix-behaviour-only.patch` (EXIT 0) →
`build-2-green-restored.log` EXIT=0 → `ctest -R "RoutingGraph"` EXIT=**0**,
`test-2-green.log` 4/4 passed. The defect is also reproduced on the pre-fix
binary with the committed asset moved aside: `test-4b-prefix-repro.log` EXIT=0
with the same `bootstrap capture` warning (round 1 log folder).

**ASK: the test is deterministic — name the seam or injected values it uses.**
No sleeps, no polling, no wall clock. The seam is the environment variable
`LMMS_ROUTING_GRAPH_REFERENCE_FILE`, which `referencePath()`
(`tests/src/core/RoutingGraphLiveTest.cpp:211-215`) reads to choose the file the
comparison reads. The missing path is created by the test itself inside a
`QTemporaryDir` that it owns, and the child process is waited for
(`waitForFinished`, a bound, not a timing assumption). The assertion is on the
child's exit code and on its own output lines, not on elapsed time.

**ASK: the fix is at the cause and complete — every caller and sibling checked.**
Callers of the changed code: `referencePath()` has exactly one caller, the
equivalence slot it was introduced for (checked with the fff grep on the tree).
Siblings of the pattern: `tests/src/core/RoutingGraphScheduleTest.cpp:474-490`
already fails on a missing reference (`QTest::qVerify(false, …)`) and is
unchanged and still green (`test-2-green.log`, `RoutingGraphScheduleTest` Passed);
`tests/src/core/MixerAbRegressionTest.cpp:189-200` still has the old
warn-and-return shape for a *different* asset (`tests/reference/mixer-ab-render.raw`)
— it is a separate finding, listed under Other findings, not touched here.
`docs/ROUTING-GRAPH-LIVE.md` states no bootstrap behaviour, so nothing there
went stale.

**ASK: no collateral damage — old projects and saved data, and any limit or check added.**
No product code changed: the diff is confined to `tests/` (one inherited test
file, one new test file, three manifests, one CMake target registration), so
project load/save, undo, the transport and the command surface are untouched
(the commands snapshot canary is untouched by construction). With the asset
present the live test behaves exactly as before — same render SHA-256
`323109a4…` and the same 4/4 family result in `test-2-green.log` and r1's `test-3.log`.
The new guard adds a check that only fires when the reference cannot be read;
it is exercised by its own control slot in the other direction, so it cannot
reject a legitimate run.

**ASK: "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract."**
Not applicable — verdict is FIXED, with the pre-fix code and the live
reproduction quoted above.

## Other findings

* `tests/src/core/MixerAbRegressionTest.cpp:189-200` has the same defect for a
  different asset: an absent `tests/reference/mixer-ab-render.raw` prints
  `AB_EVIDENCE reference MISSING ... (bootstrap capture)` and passes. Same cause,
  different reference; out of scope for this cluster (it is a separate finding,
  and changing it would move a second test's contract in this commit).
* `tests/fork-sources.txt` does not carry `tests/src/core/RoutingGraphLiveTest.cpp`
  although that file is fork-NEW and its own recipe derives it; the manifest was
  already non-reproducing for that path before this change. This cluster added
  its new file to both manifests and left the pre-existing gap alone.
