FIXED

# Cluster new-p8-77-port — Undo can delete WAVs created by another process during a mastering run

## Decision: REAL, fixed here by porting the accepted fix

The accepted fix is `541eab7651` on `bugs/qwen-new-p8-77` ("control: undo removes only the files a
mastering run reported"), and it is **not** an ancestor of this branch:
`git merge-base --is-ancestor 541eab7651 HEAD` → `NOT-ancestor`. The defect is still present on this
line, and I re-applied the fix by hand (no merge, no cherry-pick, no rebase).

Evidence on this line before the change (`git show HEAD:src/core/ControlMasteringSupport.cpp`):

- `:397-405` — `filesCreatedBy(const QStringList& before, const QStringList& after)` is a plain set
  difference between two directory listings.
- `:593-595` — `completeMasteringRun()` built `created` as
  `filesCreatedBy(run->before.keys(), masteringWavFiles(run->outDir))`: every `.wav` that appeared in
  `out_dir` between the run's capture and its completion, whoever wrote it.
- `recordMasteringUndo()` (`:295`) records that list as the run's inverse, and `applyMasteringInverse()`
  (`:249`) **removes** every path in it. So a `.wav` another process wrote into `out_dir` while the
  child rendered was recorded as this run's own output and deleted by `control.undo` — and by Ctrl+Z.
- `out_dir` is the caller's absolute directory, shared with other processes by design
  (`src/core/ControlCommandsMasteringRun.cpp:188` requires an absolute path; the command's own note
  tells the caller to "Master into an empty directory").

The run's own report already names what it wrote, so ownership can be declared instead of inferred:
`src/core/MasteringReport.cpp:166` writes `source_render_file` from `MasteringJob::sourceRenderFile()`
(`src/core/MasteringJob.cpp:317`), and `:145` writes `candidates[].file` from
`MasteringJob::pathForCandidate()` (`src/core/MasteringJob.cpp:306`). Both are built from the caller's
`out_dir` with `QDir::filePath`, and `QDir` cleans its own path (Qt docs, `QDir::setPath`: "The path
is cleaned of redundant ".", ".." and of multiple separators"), so the report's paths are exactly the
shape `masteringWavFiles()` produced.

## The fix (one product file, `src/core/ControlMasteringSupport.cpp`)

- `reportedRunFiles()` (`:402`) — the report's `source_render_file` plus every `candidates[].file`.
- `isRunOutputPath()` (`:418`) — a path the run may own: absolute, a `.wav`, directly inside the
  directory the caller named. A report that names something outside `out_dir` cannot reach outside it.
- `filesCreatedByRun()` (`:438`) — the reported paths minus every path the before-state capture
  already held, de-duplicated. A replaced revision is what the capture restores, never something the
  run created.
- `completeMasteringRun()` (`:642`) — `created` now comes from the report:
  `filesCreatedByRun(report, run->outDir, run->before)`. Nothing else in the completion changed: same
  journal step, same single `recordMasteringUndo()` call, same run document, same stale-completion
  guard and rollback.
- The two comments that stated the old mechanism (the doc comment above
  `masteringRunInverse`, `:560-567`, changed line `:564`; and the `mechanism` string at `:597-600`)
  now state the report-based one. `include/ControlMasteringSupport.h`
  needed no change: its declarations (`:162-166`, `:186-203`) already describe the capture and the
  `created_not_yet_known` ACK, both untouched.

Sibling and caller check:

- `recordMasteringUndo` has one definition (`:295`) and one call site (`completeMasteringRun:642`);
  `filesCreatedBy` had exactly one caller, which is the line replaced.
- The other reader of the same report keys is `lastRunFiles()` (`src/core/ControlCommandsMastering.cpp:122-134`),
  the `mastering.get_state` live-facts read-back. It is deliberately **not** filtered by directory and
  was left alone: it answers "what the last run reported and what those files hold now", not "what
  undo owns".
- `masteringWavFiles()` keeps its two other users: `captureMasteringWavDirectory()` (`:145`) for the
  before-state and `runResultDocument()`'s live `files` facts (`:450`). Both must keep seeing every
  `.wav` in the directory, including one another process wrote — the fix only narrows what undo may
  *remove*.
- No limit or check was added. `MasteringCaptureLimitBytes` and the capture path are untouched, so a
  directory that legitimately exceeds nothing new is refused, and old projects/data are unaffected
  (this file has no persistence of its own; the run document keeps the same keys).
- No control command added (`doc-figures` still measures 935 ids / 78 groups), nothing new on the
  audio thread (the completion runs on the application thread from `QProcess::finished`), and the undo
  stays one step: `recordMasteringUndo` is called once with one `addUndoStep`.

## Test matrix

| path | what drives it | expected and seen |
|---|---|---|
| normal | report names the source render and one candidate; a captured revision is overwritten | `created` = the two new files; undo removes them and restores the revision byte-exact; one journal step |
| foreign file (the bug) | a `.wav` another process wrote into `out_dir` after the capture, not named by the report | not in `created`; survives undo with its bytes |
| containment | report also names a `.wav` outside `out_dir` | rejected by `isRunOutputPath`; never removed |
| failure | removal/write refused by the filesystem | unchanged cluster-4056 behaviour: typed `Refused` through `recordActionRestoreFailure` (existing slots still pass) |
| exhaustion | before-state capture over `MasteringCaptureLimitBytes` | unchanged; no new bound, the capture path is untouched |
| reconfiguration | a second run into a different directory / a report naming an old directory's file | `isRunOutputPath` compares against the current run's `out_dir`, so an old path is not owned |
| audio thread | completion is driven by `QProcess::finished` on the application thread | no allocation/lock/log added to audio-thread code; only UI-thread helpers changed |
| platform | GCC 16.2.1 / Qt 6.12 here; hosted CI also builds Qt 5 and MSVC | new code is `QStringList`/`QFileInfo`/`QDir`/`QJsonObject` only: no POSIX API, no Qt-6-only API |

## Regression test: `tests/src/core/MasteringUndoFailureTest.cpp:256`

`undoRemovesOnlyTheFilesTheRunReported()` was added to the **existing** mastering-undo test file (the
area's file), so no `tests/CMakeLists.txt`, `tests/fork-sources.txt` or `tests/all-sources.txt` entry
was needed.

What it does: `QTemporaryDir` world, a revision captured through the product's own
`captureMasteringWavDirectory`, the source render + one candidate + one foreign `.wav` written into
`out_dir`, and a report written by the test that names the first two and a path outside `out_dir`;
then it drives the exported completion seam exactly as production does
(`setMasteringPendingRun` + `setMasteringRunState("running")` + `completeMasteringRun(run, true, 0)`),
reads `masteringLastRun()`'s `created`, and calls `Engine::projectJournal()->undo()` once.

Deterministic: no child process, no clock, no sleep, no threads, no event-loop timing. The test writes
the report and the files itself; the only injected values are the two byte buffers and the report.

Assertions: `created` excludes the foreign file and the outside path, contains the source render and
the candidate, excludes the replaced revision, `created_count == 2`, a journal step was recorded, and
after one undo the run's two outputs are gone, the foreign file is untouched with its bytes, the
outside file still exists and the replaced revision is byte-exact — with no restore failure reported.

## Evidence: commands and EXIT codes

`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-77-port.r2/logs`

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target MasteringUndoFailureTest -j4` | 0 | `build-1-red.log` |
| RED test (product code unmodified) | `cd build/tests && ctest -R '^MasteringUndoFailureTest$' --output-on-failure` | **8** | `test-1-red.log` — `FAIL! …undoRemovesOnlyTheFilesTheRunReported() '!created.contains(foreign)' returned FALSE`, `Totals: 6 passed, 1 failed` |
| GREEN build | `cmake --build build --target MasteringUndoFailureTest -j4` | 0 | `build-2-green.log` |
| GREEN test | `cd build/tests && ctest -R '^MasteringUndoFailureTest$' --output-on-failure` | **0** | `test-2-green.log` |
| GREEN cases | `cd build/tests && ./MasteringUndoFailureTest` | 0 | `qtest-1-green.log` — `Totals: 7 passed, 0 failed, 0 skipped` |

### 4b — the test catches the bug (product patch reverted, test kept)

| Step | Command | EXIT | Log |
|---|---|---|---|
| capture the product patch | `git diff -- src/core/ControlMasteringSupport.cpp > $LOGS/fix.patch` | 0 (`GIT_DIFF_EXIT=0`, 103 lines) | `proof-revert-1.log` |
| revert | `git apply -R $LOGS/fix.patch` | **0** (`GIT_APPLY_R_EXIT=0`) | `proof-revert-1.log` |
| rebuild | `cmake --build build --target MasteringUndoFailureTest MasteringSequenceTest -j4` | 0 (`BUILD_EXIT=0`) | `proof-revert-2.log` |
| run | `cd build/tests && ctest -R '^MasteringUndoFailureTest$' --output-on-failure` | **8** (`CTEST_RED_EXIT=8`) | `proof-revert-2.log` — the same assertion, `Totals: 6 passed, 1 failed` |
| re-apply | `git apply $LOGS/fix.patch` | **0** (`GIT_APPLY_EXIT=0`) | `proof-reapply-1.log` |
| rebuild (`zene` too) | `cmake --build build --target MasteringUndoFailureTest zene -j4` | 0 (`BUILD_EXIT=0`) | `proof-reapply-1.log` |
| run | `cd build/tests && ctest -R '^MasteringUndoFailureTest$' --output-on-failure` | **0** (`CTEST_GREEN_EXIT=0`) | `proof-reapply-1.log` |

## Family runs

| Step | Command | EXIT | Log |
|---|---|---|---|
| build family + `zene` | `cmake --build build --target zene MasteringTest MasteringTestSourceMix MasteringSequenceTest ReversibilityUndoTest ReversibilityContractTest RevisionRestoreCreatedFileUndoTest -j4` | 0 | `build-3-zene-family.log` |
| family | `cd build/tests && ctest -R '^(MasteringUndoFailureTest\|MasteringTest\|MasteringTestSourceMix\|MasteringSequenceTest\|ReversibilityUndoTest\|ReversibilityContractTest\|RevisionRestoreCreatedFileUndoTest)$' --output-on-failure` | **8** (6 of 7 pass) | `test-3-family.log` |
| control family (real binary, real render, socket) | `cd build/tests && ctest -R '^(ControlMasteringCommands\|ControlMasteringRunBound)$' --output-on-failure` | **0** | `test-4-control-family.log` — `ControlMasteringCommands` 8.06 s, `ControlMasteringRunBound` 44.84 s, both Passed |

The one family failure is `MasteringSequenceTest`, and it is environmental, not this change:
`FAIL! …aNewMasteringDocumentStartsAnEmptyRelease() 'made.ok' returned FALSE. (the mastering template
could not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt)`.
`~/.cache` is a read-only mount in this sandbox (`mkdir -p /home/kruzzzzy/.cache/writeprobe` →
`mkdir: cannot create directory …: Read-only file system`, EXIT 1), and the same test fails with the
product patch **reverted** (`CTEST_SEQ_EXIT=8` in `proof-revert-2.log`), so it fails without my change
too.

`ControlMasteringCommands` is the load-bearing sibling here: it starts the real binary, runs a real
five-candidate mastering render and asserts `created_count == CANDIDATES + 1` (`tests/control-mastering-commands.py:299`),
then takes the run back twice over. It passes, so a normal run's `created` set is unchanged.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — **EXIT 1**, and
it printed **no table** (`gate-feature-1.log`):

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a3…' is not allowed in a Bunny lane
…
subprocess.CalledProcessError: … returned non-zero exit status 97.
FEATURE_CHECK_EXIT=1
```

`feature_check.py:52-61` computes the ratchet baselines with that `git checkout`; the cache file it
would otherwise read (`gate-baselines/23cd3568d9a36b46186ada831ed4f536e29749f2.json`) does not exist
(`ls …/gate-baselines | awk '/^23cd3568/'` → empty) and cannot be created: the mount is read-only
(`mount`: `type btrfs (ro,…)`; `touch …/gate-baselines/probe.txt` → `Read-only file system`, EXIT 1).
I did not fabricate a baseline file.

The same rows were therefore run directly (`gate-rows-1.log`):

| Row | Command | EXIT | Log |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` — `935 ids / 78 groups`, `RESULT: PASS` (no control command added) |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` — `PASS (check mode: no regressions)`; no new file, `MasteringUndoFailureTest.cpp` is 360 lines |
| unregistered-tests | `bash tests/unregistered-tests-gate.sh` | 0 | `gate-unregistered-tests.log` |
| complexity | `bash tests/complexity-gate.sh --check` | **2** | `gate-complexity.log` — `lizard is not installed — run: pip install lizard`; nothing was measured |

The complexity row could not be executed: `python3 -c "import lizard"` raises `ModuleNotFoundError` on
this machine and the lane has no network to install it. By hand, the new functions are
`reportedRunFiles` CCN 4 (a `for` and two `if`s over a base of 1), `isRunOutputPath` CCN 1 and
`filesCreatedByRun` CCN 5 (`for`, `if`, two `||`), all under the 10 target; the new test slot is CCN 2.
The file is 662 lines, not a new file, so the 500-line rule does not apply to it.

## Self-check

`python3 …/qwen/submit_check.py <worktree> new-p8-77-port` prints
`PASS commits on the branch`, `PASS working tree clean`, `PASS report`, `PASS tests added or changed`,
and one `FAIL gates (feature_check.py)`; `SUBMIT_CHECK_EXIT=1` (`submit-check-1.log`). Every ASK is
answered below with the evidence.

- **ASK — the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `CTEST_RED_EXIT=8` (`proof-revert-2.log`, `Totals: 6 passed, 1 failed`, the same assertion
  as the untouched-tree RED `test-1-red.log`). Re-applied: `CTEST_GREEN_EXIT=0`
  (`proof-reapply-1.log`), `Totals: 7 passed, 0 failed, 0 skipped` (`qtest-1-green.log`).
- **ASK — the test is deterministic.** It writes its own report and files and calls
  `completeMasteringRun`, the exported completion seam `QProcess::finished` drives in production:
  no render, no child process, no sleep, no wall clock, no threads, no event-loop timing. The only
  injected values are the file bytes and the JSON report.
- **ASK — the fix is at the cause and complete.** One definition and one call site of the changed
  helper (`recordMasteringUndo`/`filesCreatedByRun`); the other report reader (`lastRunFiles`) and the
  two other `masteringWavFiles` users keep their unchanged semantics; `captureMasteringWavDirectory`
  and `MasteringCaptureLimitBytes` are untouched. The real-run siblings
  (`ControlMasteringCommands`, `ControlMasteringRunBound`) pass.
- **ASK — no collateral damage.** The success path is asserted byte-exact, `ControlMasteringCommands`
  proves a real run's `created` set is unchanged (`created_count == CANDIDATES + 1`), no persisted
  format changed, and no new limit or check exists that could reject another caller.
- **ASK — ALREADY-FIXED/FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the RED
  runs are the evidence that the defect was real on this line.
- **The one `FAIL gates (feature_check.py)`, answered.** That script exits 1 before printing any row
  because it computes its ratchet baselines with
  `git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a3…`, which the lane guard refuses
  (`gate-feature-1.log`), and the cache file it would otherwise read does not exist
  (`ls …/gate-baselines | awk '/^23cd3568/'` → empty) and cannot be created: the mount is read-only
  (`mount`: `type btrfs (ro,…)`; `touch …/gate-baselines/probe.txt` → `Read-only file system`, EXIT 1).
  I did not fabricate a baseline: an empty one would make every pre-existing item look new. The eight
  rows it would print were run directly instead: seven PASS at EXIT 0, and `complexity` EXIT 2 because
  `lizard` is not installed (`gate-rows-1.log`).
- **Verdict with evidence.** REAL: the pre-fix source and the call site are cited above by
  `git show HEAD:…` line numbers, the accepted fix is shown to be absent from this branch by
  `git merge-base --is-ancestor`, and the RED run reproduced the defect.
- **Realtime/undo/commands.** No audio-thread code touched (the completion is application-thread
  code), the undo is still one `addUndoStep` call, and no command id was added — `doc-figures` measures
  the same 935 ids / 78 groups.
- **Registration/gates.** `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
  `check-namespace`, `no-tautology`, `doc-figures`, `file-length` and `unregistered-tests` all exit 0.
  `complexity` could not run (no `lizard`, EXIT 2) and is hand-counted above.

## Other findings

- `feature_check.py` cannot run in a Bunny lane at all: its baseline cache lives on the read-only
  `zene-bunny-fix` mount and its fallback is a `git checkout` the lane guard refuses. The ratchet rows
  are therefore only verifiable by running the gate scripts directly, and the missing `lizard` stays
  invisible behind that failure.
- `MasteringSequenceTest` fails on this machine because it writes a document template under
  `~/.cache`, which is read-only in this sandbox. It fails identically without this change and is not
  caused by it.
