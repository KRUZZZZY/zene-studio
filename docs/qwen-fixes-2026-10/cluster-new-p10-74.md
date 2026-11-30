FIXED

# Cluster new-p10-74 — a completed mastering run reported every captured wav as replaced

## Decision: REAL

On this branch's HEAD the count was the size of the whole before-state capture
(`git show HEAD:src/core/ControlMasteringSupport.cpp`):

```
452:  result.insert(QStringLiteral("created_count"), created.size());
453:  result.insert(QStringLiteral("replaced_count"), before.size());
```

`before` is filled by `captureMasteringWavDirectory` (`src/core/ControlMasteringSupport.cpp:145-186` at HEAD) from
`masteringWavFiles` (`:121-143`), which enumerates **every** `.wav` in the output directory — deliberately, because
undo has to be able to write any of them back. So a wav that has nothing to do with the candidate set (a take of
another mix sitting beside the names `MasteringJob::pathForCandidate` writes, `src/core/MasteringJob.cpp:301-307`)
was counted as a revision the run replaced.

The intended contract is the run's own account of what it wrote.
`docs/reports/LANE-STATE-MASTERING-SURFACE.md:163` measures "a second run **replaces** the first run's six files
(`replaced_count 6`)" — on a re-run those six ARE the source render plus the five candidates, i.e. the prior files
the run wrote over. Both are named by the child's report: each candidate's `file`
(`src/core/MasteringReport.cpp:145`) and `source_render_file` (`:166`); the child is given the same `-o <out_dir>`
(`src/core/ControlCommandsMasteringRun.cpp:249-253`) and `out_dir` is validated absolute (`:188`), so those paths
are the captured paths' own spelling.

Reproduced on the unmodified tree before any product change (`test-1-red.log`, ctest EXIT 8):

```
FAIL!  : MasteringRunReportTest::replacedCountExcludesWavsTheRunNeverWrote()
         'intField(run, "replaced_count") == 1' returned FALSE.
         (replaced_count is 2; the run wrote one of the two prior wavs)
```

## The fix (one product file, no header change, no command)

`src/core/ControlMasteringSupport.cpp` only:

| Where | What |
|---|---|
| `:407-428` `filesWrittenBy(report)` | the paths the run's own report says it wrote: `source_render_file` plus each candidate's `file`; empty keys are skipped |
| `:430-448` `replacedCount(before, report)` | counts the captured paths that appear in that set |
| `:498` | `replaced_count` is `replacedCount(before, report)`, not `before.size()` |

Why the report and not a byte comparison: a re-run of an unchanged session re-renders identical bytes into the
same candidate names — it DID replace those files, and the surface's `replaced_count 6` measurement is exactly that
case; counting only "bytes that differ" would report 0 there. Why not a `created`-style directory diff: a prior file
the run overwrote still exists, so the directory cannot tell it from one the run never touched.

Callers and siblings checked:

- One producer of the field (`runResultDocument`, called once from `completeMasteringRun:641`). The ACK path
  (`masteringRunInverse(outDir, QStringList(), before, false)`, `ControlCommandsMasteringRun.cpp:390`) carries no
  count, so nothing else had to move.
- The undo capture is unchanged: `recordMasteringUndo(created, run->before)` (`:640`) still receives every captured
  file, and the recorded step still removes what the run created and writes every prior revision back — slot 1 of
  the test runs that undo and checks it byte for byte.
- `masteringCaptureJson`'s `before.held_before` still lists the whole capture: it is the capture, not a claim about
  replaces.
- `created`/`created_count` stay directory-measured and unchanged: "a file that is here now and was not before" is
  only answerable from the directory, and it is a different question (see Other findings).
- The wider type is unchanged: still an `int` under the same JSON key; `ControlCommandsMastering.cpp:188-192` only
  names the field, and no command id, snapshot or reversibility row moved.

## Round 2 — redundant components in the accepted output path (the reviewer's point)

The round-1 fix compared the child's reported paths with the captured keys literally. The capture keys are built by
`masteringWavFiles` → `QDir::absoluteFilePath` (`src/core/ControlMasteringSupport.cpp:139`), and a QDir absolute
path never holds redundant `.`, `..` or doubled separators. The child builds its report paths as
`QDir(m_outputDirectory).filePath(name)` (`src/core/MasteringJob.cpp:301-307`) from the `-o` argument verbatim, and
`QDir::filePath` keeps its parent's spelling. An accepted `out_dir` such as `/tmp/x/./out` IS absolute — so
`ControlCommandsMasteringRun.cpp:188` accepts it — and it made every reported path differ from its captured key:
`replaced_count` was 0 while the run had rewritten files.

Reproduced this round with the normalisation reverted (`test-2-red-without-fix.log`, ctest **EXIT 8**):

```
FAIL!  : MasteringRunReportTest::replacedCountNormalizesAbsoluteOutputPaths() Compared values are not the same
   Actual   (intField(masteringLastRun(), "replaced_count")): 0
   Expected (2)                                             : 2
   Loc: [../../tests/src/core/MasteringRunReportTest.cpp(270)]
FAIL!  : MasteringRunReportTest::replacedCountNormalizesParentReferenceOutputPaths() Compared values are not the same
```

The fix is in `filesWrittenBy` (`src/core/ControlMasteringSupport.cpp:416-428`): both kinds of reported path are
normalised with `QDir::cleanPath` before they are compared with the captured keys (`:420` for
`source_render_file`, `:425` for each candidate `file`). `cleanPath` is a pure string function — no filesystem
access, no symlink resolution — so it cannot merge two different directories, and the captured keys need no change
because `QDir::absoluteFilePath` has already normalised them.

That the capture side needs nothing is measured, not assumed: `replacedCountNormalizesParentReferenceOutputPaths`
captures an accepted path spelled `<out>/sub/..` and completes a run whose report names
`<out>/sub/../01_streaming-14.wav`; it passes with only the report-side normalisation, and its `created_count 0`
shows the captured keys and the directory scan agree about the spelling too.

Siblings of that comparison re-checked for the same trap: `created`/`created_count` (`completeMasteringRun:638-639`)
compares `before.keys()` with `masteringWavFiles(outDir)` — both product-built, so both normalised — and
`masteringFileFacts` only ever emits `QDir` absolute paths. The undo capture keys are the same normalised paths and
are written back by path, so nothing there moved.

## Test: `tests/src/core/MasteringRunReportTest.cpp` (new file, 332 lines)

Driven through `completeMasteringRun` — the product's own completion path — on real files under a `QTemporaryDir`,
with the child's report laid down as JSON (no child process is started; the `QProcess` the run owns is never started
and is only handed to the event loop). Registered in `tests/CMakeLists.txt` (list entry + `QT_QPA_PLATFORM=offscreen`
property), `tests/fork-sources.txt`, `tests/all-sources.txt`, and the `tests/CMakeLists.txt` change in
`tests/upstream-modifications.txt`.

| Case (slot) | Path it covers | Verdict against the fix |
|---|---|---|
| `replacedCountExcludesWavsTheRunNeverWrote` | reconfiguration: an `unrelated-take.wav` beside one candidate the run rewrites and one it writes fresh | **FAILS before** (`replaced_count is 2`), PASSES after (1); `created_count` 1; the unrelated file keeps its bytes; then ONE journal undo restores the replaced file byte for byte, removes the created one and leaves the unrelated one alone |
| `replacedCountHoldsEveryPriorFileTheRunRewrote` | normal path: a second run over the first run's directory, rewriting its source render and both candidates | passes both ways (3 replaced, 0 created) — this is the contract the fix must not narrow |
| `replacedCountNormalizesAbsoluteOutputPaths` | reconfiguration: the accepted `out_dir` is `.../out/.`, so every reported path carries a redundant `.` | **FAILS before** the normalisation (0 instead of 2), PASSES after |
| `replacedCountNormalizesParentReferenceOutputPaths` | reconfiguration: the accepted `out_dir` is `.../out/sub/..`, redundant by a parent reference | **FAILS before** the normalisation (0 instead of 2), PASSES after; `created_count` 0 shows the capture and the directory scan agree about the spelling |
| `aRunWithoutAReportPublishesNoReplacedCount` | failure: a completion whose child wrote no report | passes both ways: state `failed` with a reason, `last_run` still empty, the directory untouched |

- Exhaustion: the capture bound (`MasteringCaptureLimitBytes`) is checked before the run starts and is untouched by
  this change; the real socket path is covered by the `ControlMasteringRunBound` family test below, which passed.
- Audio thread: nothing here runs on it. The completion is a slot on `QProcess::finished` on the application thread;
  the new helpers are pure JSON/QString work over the captured map. No allocation, lock, wait, I/O or log was added
  to any render or process path.
- Platform: Qt 5/6-compatible API only (`QDir`, `QJsonObject`, `QJsonArray`, `QStringList`); no POSIX or Windows-only
  call; no absolute-path string test (paths come from `QDir::filePath`/`QTemporaryDir`).

## Evidence (`LOGS = /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-74.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| build system refresh (new test target) | `cmake --build build --target cmake_check_build_system` | 0 | `configure-1.log` |
| RED build attempt 1 | `cmake --build build --target MasteringRunReportTest -j4` | **2** | `build-1-red.log` — my test's own compile error (`ControlResult` incomplete; `ControlRegistry.h` was not included) |
| RED build | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-2-red.log` |
| RED test (unfixed product code) | `cd build/tests && ctest -R MasteringRunReportTest --output-on-failure` | **8** | `test-1-red.log` — `Totals: 4 passed, 1 failed` |
| GREEN build | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-3-green.log` |
| GREEN test | `cd build/tests && ctest -R MasteringRunReportTest --output-on-failure` | **0** | `test-2-green.log` |
| `zene` rebuilt | `cmake --build build --target zene -j4` | 0 | `build-4-zene.log` |
| family targets | `cmake --build build --target MasteringTest MasteringTestSourceMix MasteringUndoFailureTest MasteringSequenceTest MasteringReleaseGuiTest MasteringChoicesGuiTest -j4` | 0 | `build-5-family.log` |
| family run, first attempt | `cd build/tests && ctest -R 'Mastering\|mastering' --output-on-failure` | **8** | `test-3-family.log` — 6 `Not Run` (those binaries had never been built in this tree), not failures |
| family run | `cd build/tests && ctest -R 'Mastering\|mastering' --output-on-failure` | **8** | `test-4-family.log` — 11/12 passed; the one failure is `MasteringSequenceTest`, unrelated and pre-existing (see Other findings) |

The family is `MasteringRunReportTest`, `MasteringTest`, `MasteringTestSourceMix`, `MasteringSequenceTest`,
`MasteringUndoFailureTest`, `MasteringReleaseGuiTest`, `MasteringChoicesGuiTest`, and the five socket-driven
`ControlMastering{Commands,Choices,RunBound,Quit,Sequence}` tests — the last group runs the real `build/zene` and a
real `mastering.run` over the control socket, and all five passed (EXIT 0 each; see the log).

### 4b — the test catches the bug (product file reverted, test kept)

| Step | Command | EXIT | Log |
|---|---|---|---|
| capture the product patch | `git diff -- src/core/ControlMasteringSupport.cpp > $LOGS/fix.patch` | 0 | `fix.patch` (65 lines) |
| revert | `git apply -R $LOGS/fix.patch` | **0** (`GIT_APPLY_R_EXIT=0`) | `proof-revert.log` |
| rebuild | `cmake --build build --target MasteringRunReportTest MasteringSequenceTest -j4` | 0 | `build-6-reverted.log` |
| run | `cd build/tests && ctest -R 'MasteringRunReportTest\|MasteringSequenceTest' --output-on-failure` | **8** | `test-5-red-without-fix.log` — `FAIL! ... replaced_count is 2` |
| re-apply | `git apply $LOGS/fix.patch` | **0** (`GIT_APPLY_EXIT=0`) | `proof-reapply.log` |
| rebuild | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-7-reapplied.log` |
| run | `cd build/tests && ctest -R MasteringRunReportTest --output-on-failure` | **0** | `test-6-green-with-fix.log` |
| `zene` rebuilt with the fix | `cmake --build build --target zene -j4` | 0 | `build-8-zene-final.log` |

### Round 2 evidence (`LOGS2 = /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-74.r2/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| build with the normalisation | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-1.log` |
| test, normalisation in place | `cd build/tests && ctest -R MasteringRunReportTest --output-on-failure` | **0** | `test-1.log` |
| every case, incl. the two normalisation slots | `cd build/tests && ./MasteringRunReportTest` | 0 | `qtest-1.log` — `Totals: 7 passed, 0 failed, 0 skipped` |
| capture the normalisation patch | `git diff 2de6cdb9d6 -- src/core/ControlMasteringSupport.cpp > $LOGS2/fix.patch` | 0 | `fix.patch` (19 lines) |
| revert it | `git apply -R $LOGS2/fix.patch` | **0** (`GIT_APPLY_R_EXIT=0`) | `proof-revert.log` |
| rebuild | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-2-red.log` |
| run (must fail) | `cd build/tests && ctest -R MasteringRunReportTest --output-on-failure` | **8** | `test-2-red-without-fix.log` — `Totals: 5 passed, 2 failed`; `replaced_count` 0 vs 2 at `:270` |
| re-apply | `git apply $LOGS2/fix.patch` | **0** (`GIT_APPLY_EXIT=0`) | `proof-reapply.log` |
| rebuild | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-3-green.log` |
| run (must pass) | `cd build/tests && ctest -R MasteringRunReportTest --output-on-failure` | **0** | `test-3-green.log` |
| `zene` rebuilt | `cmake --build build --target zene -j4` | 0 | `build-4-zene.log` |
| family | `cd build/tests && ctest -R 'Mastering\|mastering' --output-on-failure` | **8** | `test-4-family.log` — 11/12 passed, the same pre-existing `MasteringSequenceTest` failure (see Other findings) |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — **EXIT 0**
(`gate-feature-1.log`, `gate-feature-run.log`):

```
feature-check kads-new-p10-74 (base 34b5e30a2, 6 changed files)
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

The complexity row is PASS for a weaker reason than the others and I am not going to hide it: this machine has no
`lizard` (`build/feature-check/complexity.log`: "lizard is not installed — run: pip install lizard"), so the gate
produced no item at all. By hand the new functions are CCN 4 (`filesWrittenBy`: one `for`, two `if`) and CCN 3
(`replacedCount`: one `for`, one `if`), both under 10; every test helper and slot is a straight line or a single
loop. The new file is 275 lines, under the 500-line rule; `ControlMasteringSupport.cpp` was already 614 lines before
this change (now 659) and is not a new file.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Both directions
  were run this session: `git apply -R fix.patch` (EXIT 0) + rebuild (EXIT 0) → `ctest` **EXIT 8**
  (`test-5-red-without-fix.log`, `replaced_count is 2`); `git apply fix.patch` (EXIT 0) + rebuild (EXIT 0) →
  `ctest` **EXIT 0** (`test-6-green-with-fix.log`). The first RED, on the untouched tree before any product edit,
  was the same EXIT 8 (`test-1-red.log`).
- **Round 2 — the reviewer's point (redundant components in an accepted output path).** Reproduced with the
  normalisation reverted: `replaced_count` 0 instead of 2 at `MasteringRunReportTest.cpp:270`, ctest **EXIT 8**
  (`test-2-red-without-fix.log`); green with it (`test-3-green.log`, **EXIT 0**). The fix normalises both reported
  path kinds with `QDir::cleanPath` in `filesWrittenBy` (`src/core/ControlMasteringSupport.cpp:420`, `:425`), and two
  slots cover it: the `/./` spelling the reviewer measured and a `/sub/..` spelling. The parent-reference slot also
  asserts `created_count 0`, which is the evidence that the capture side is already normalised by
  `QDir::absoluteFilePath` and needs no second normaliser.
- **The test is deterministic.** It injects everything the completion reads: the captured before-state (from the
  product's own `captureMasteringWavDirectory`), the file bytes, the accepted directory's spelling for the
  normalisation slots (`.../out/.` and `.../out/sub/..`), and the child's report document, which is written to a file
  the test owns. Nothing waits: no sleep, no timer, no thread, no clock, no child process. The only ordering is the
  journal's LIFO stack, and the undo assertion runs immediately after the completion it belongs to in the same slot.
- **The fix is at the cause and complete.** The field had one producer; the count now comes from the run's own record
  of what it wrote. `created`/`created_count`, the undo capture, `masteringCaptureJson`, the ACK's transaction record
  and every command id are untouched (checked above, each with its line). The one re-entry point into
  `recordMasteringUndo` still gets the whole capture, and slot 1 proves the undo still takes the run back byte for
  byte and leaves the unrelated wav alone.
- **No collateral damage.** Saved projects and session data are not read or written by this change (no persistence
  path was touched). No limit or check was added or moved, so no caller that legitimately exceeds one is affected. The
  documented re-run case still reports the prior revisions it wrote (slot 2), and the five socket-driven
  `ControlMastering*` tests that exercise the real command path passed.
- **`ALREADY-FIXED`/`FALSE-POSITIVE` evidence:** not applicable — the verdict is FIXED and the pre-fix line is cited
  at the top of this report.
- **Not due here (non-feature unit):** no GUI path, no command id, no reversibility class and no snapshot were
  changed, so no GUI harness or screenshot evidence applies. No file matching `src/core/Song*`, `*Record*`, `*Undo*`,
  `*Transport*`, `Take*` or `AudioEngine*` was touched, so no state-sequence artifact is due.
- **Completion check:** `python3 .../qwen/submit_check.py <worktree> new-p10-74` → **EXIT 0**, `RESULT: PASS - submit`
  (`submit-check-1.log`): no FAIL row, and the five ASK items are the five answers above.

## Other findings

- `MasteringSequenceTest` fails in this session with 6 cases, and it fails identically with my product change
  reverted (`test-5-red-without-fix.log`, same 6 cases): its `initTestCase` fixture cannot write its document
  template because `~/.cache` is mounted read-only here — `aNewMasteringDocumentStartsAnEmptyRelease` reports "the
  mastering template could not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/
  mastering.mpt", and `touch /home/kruzzzzy/.cache/probe` answers `Read-only file system` (my shell, this session).
  Nothing in that test's path is this cluster's code. Not fixed here.
- `created`/`created_count` have the mirror-image weakness of the bug fixed here: a `.wav` that appears in the output
  directory while the run is in flight is reported as created (and removed by undo), although the run did not write
  it. Unlike `replaced`, the directory is the only place that fact can be measured from, and narrowing it would make
  undo skip a file it currently refuses to guess about. Out of scope for this finding; listed so it is not lost.
