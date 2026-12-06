FIXED

# Cluster 5399 — completed stem jobs retained all four result buffers for the manager's life

## What was wrong (REAL, cause confirmed in the code)

`StemJobManager` keeps its jobs in `SharedState::jobs`. Before this fix that map was only ever
inserted into, and a finished job's four stem buffers were stored on the job and never released:

- `src/core/StemJobManager.cpp:211` (base): `m_state->jobs.insert(job->id, job);` — the one write
  to the map. No `remove`, `erase`, `prune` or `release` of a job or of `Job::stems` existed
  anywhere in `StemJobManager.cpp`/`.h` (checked with the fff tools, one term each: `removeJob`,
  `prune`, `retention`, `maxJobs`, `jobs.remove`, `takeResult`).
- `src/core/StemJobManager.cpp:667` and `:686` (base): the two terminal branches store the result
  (`job->stems = stems;`, success and cancelled).
- `src/core/StemJobManager.cpp:523` (base): `workerLoop` releases only the INPUT (`job->mix.reset()`),
  which is what the finding observed: "the worker releases the input mix but never removes or
  releases results".
- `src/core/StemJobManager.cpp:315` (base): `result(jobId)` hands out a copy of the whole `StemSet`.

Four interleaved stereo float buffers per job: a three-minute clip at 44.1 kHz is
`180 * 44100 * 2 * 4 * 4` ≈ 254 MB retained per completed job, for as long as the manager lives.
The manager is a singleton in both product surfaces (`control::StemSurface`,
`include/ControlStemSupport.h:18-27`; `gui::StemSplitController::instance()`), so the growth was
per-process and unbounded. Nothing in `AGENTS.md` "Verified facts" declares this retention as
by design, and no consumer can free it: every `result()` caller only reads.

## The fix (at the cause)

1. **A bounded result-retention policy in the manager** (`include/StemSeparation/StemJobManager.h:203-204`):
   `MaxRetainedResults = 16` finished results and `DefaultResultRetentionBytes = 512 MiB` between
   them, the newest always kept. The sweep is `pruneStemResults()`
   (`src/core/StemResultRetention.cpp:53`), accounting a result as its four buffers' frames times
   `sizeof(SampleFrame)` (`stemResultBytes`, `src/core/StemResultRetention.cpp:37`).
2. **Called where a result appears**, under the mutex the store already takes, before the terminal
   signals: `src/core/StemJobManager.cpp:678` (success) and `:698` (cancelled — partial stems are
   result buffers like any other). A listener that sees `jobFinished` therefore never sees half a
   sweep, and `result()` (`:316`) serialises against it.
3. **The job itself is never dropped**, so `state()`, `progress()`, `error()` and `quality()` keep
   answering for a collected id. Because a completed job can now hold no buffers, the two result
   verbs say so instead of reporting a stem the job never lacked:
   `src/core/ControlStemSupport.cpp:100` (`releasedResultText`), used at `:328` (`takeResult`) and
   `:351` (`writeResult`).
4. The bound lives in its own translation unit (`include/StemSeparation/StemResultRetention.h`,
   `src/core/StemResultRetention.cpp`) for the reason `ControlStemWav.cpp` has one: the
   file-length ratchet reads a file as a unit, and `StemJobManager.cpp`/`ControlStemSupport.cpp`
   were already at 494/491 code lines. The regression test has its own binary
   (`tests/src/core/StemResultRetentionTest.cpp`) for the same reason; `StemJobManagerTest.cpp`
   was at exactly 500 code lines and is untouched.

Why a count bound and not only a byte bound: the first version of this fix used a 16 MiB byte
budget, and the registered `ControlStemCommands` transcript (which starts ~6 stem jobs before it
materialises the first one) then failed — a legitimate caller tripped the limit. Evidence:
`test-4-family-stem.log`, "stem job 3 completed, but its stem buffers have since been released …
(a newer job needed the room)" while `stem.tracks_create` was refused. The bound was raised until
no registered consumer can reach it (the transcript's own footprint is ≈180 MB of results), which
is the same shape `TaskCenter` already uses for its own ended-task list
(`include/TaskCenter.h:111`, `MaxFinished = 20`).

## Test matrix (what was exercised)

| Path | Test | Result |
| --- | --- | --- |
| normal: more finished jobs than the bound | `StemResultRetentionTest::testOnlyTheNewestFinishedResultsAreRetained` (18 jobs, 16 retained) | FAIL before the fix, PASS after |
| within the bound: nothing is purged | `StemResultRetentionTest::testFinishedResultsInsideTheBoundsAreKept` (4 jobs) | PASS before and after (guards over-release) |
| failure path | `StemJobManagerTest::testFailureCarriesTheBackendError`, `testMissingBackendFailsInsteadOfCrashing` — failed jobs store no stems, so the sweep has nothing to do | PASS |
| exhaustion / queue | `StemJobManagerTest::testCancelQueuedJobDoesNotWaitForTheWorker`, `testDequeueThenCancelEmitsExactlyOnce`; queued jobs carry no result and the just-finished job is always kept (`keepJobId`) | PASS |
| reconfiguration | `StemJobManagerTest::testSubmitHandsTheQualityToTheBackend` (quality per job, five managers) | PASS |
| concurrency of the sweep with readers | `StemJobManagerTest::testTerminalPayloadIsPublishedAsOneSnapshot` (reader polls `result()` from another thread; a released result is all-or-nothing, never torn) | PASS |
| the agent surface end to end | `ControlStemCommands` (real `zene`, stub ONNX model, `stem.job_start` → `job_status` → `job_result` → `tracks_create` → undo) | PASS |
| the GUI path | `StemSplitPipelineTest`, `StemSplitMenuTest`, `StemSplitBackgroundTest` (no src/gui file changed; the GUI collects its result within one poll and the newest result is never released) | PASS |
| audio thread | no audio-path file touched: the sweep runs on the manager's own worker thread and takes the same `QMutex` that `runJob` already takes there; nothing new on the render thread | n/a by construction |
| platforms | only `qint64`, `sizeof`, `QList`, `std::sort`, `std::greater`, `QHash` — builds with Qt 5 and Qt 6 and with MSVC; no Qt-6-only API, no POSIX-only check | n/a |

## Commands and exit codes (all unpiped, from `build/tests` for ctest)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5399.r1/logs`.

RED/GREEN cycle (step 4b), product patch `fix.patch` = `include/StemSeparation/StemJobManager.h`,
`include/StemSeparation/StemResultRetention.h`, `src/core/StemJobManager.cpp`,
`src/core/StemResultRetention.cpp`, `src/core/CMakeLists.txt` (the new TU's registration),
`include/ControlStemSupport.h`, `src/core/ControlStemSupport.cpp` — the test files, `tests/CMakeLists.txt`
and the two scope manifests are NOT in it, so the test still builds with the fix reverted:

```
git diff HEAD -- <the seven paths above> > logs/fix.patch          EXIT=0   (proof-4b-commands.log)
git apply -R logs/fix.patch                                       EXIT=0   (proof-4b-commands.log)
cmake --build build --target rebuild_cache                        EXIT=0   (build-11-4b-reconfigure.log)
cmake --build build --target StemResultRetentionTest zene -j4     EXIT=0   (build-12-4b-reverted.log)
build/tests/StemResultRetentionTest                               EXIT=1   (test-13-red-4b.log: FAIL!, result still 8192 bytes for job 1)
git apply logs/fix.patch                                          EXIT=0   (proof-4b-commands.log)
cmake --build build --target rebuild_cache                        EXIT=0   (build-13-4b-reconfigure.log)
cmake --build build --target StemResultRetentionTest zene -j4     EXIT=0   (build-14-4b-restored.log)
build/tests/StemResultRetentionTest                               EXIT=0   (test-14-green-4b.log: 4 passed)
```

`rebuild_cache` is needed on both sides because reverting/restoring the new source changes
`src/core/CMakeLists.txt`. The RED run is a real assertion failure, not a build failure: the test
compiles against the reverted product code (it names no new API) and fails because the old manager
still holds job 1's 8192-byte result — `test-13-red-4b.log`.

The rest of the stem family, with the fix in place:

```
cd build/tests && ctest -R "Stem|OnnxRuntimeStem" --output-on-failure   18/18 passed, EXIT=0   (test-12-family-final.log)
```

`StemResultRetentionTest`, `StemJobManagerTest`, `StemJobLoaderTest`, `StemModelStoreTest`,
`StemQualityTest`, `StemSplitPipelineTest`, `StemSplitMenuTest`, `StemSplitBackgroundTest`,
`ControlStemWavTest`, `StemPythonDiscoveryTest`, `StemPythonDiscoveryServiceTest`,
`OnnxRuntimeStemSeparatorTest`, `StemExportTest`, `ControlStemExportTest`, `ControlStemExportVerb`,
`ControlStemCommands`, `StemQualityBench`, `StemAvailabilityDocsGate` — all Passed.

Gates (step 5):

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>          EXIT=0   (gates-2-feature-check.log)
```

```
feature-check kads-5399 (base 8e48d6bd3, 12 changed files)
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

The first run of this gate was RED, and it is worth recording: `file-length` reported
`src/core/ControlStemSupport.cpp (508)`, `src/core/StemJobManager.cpp (530)` and
`tests/src/core/StemJobManagerTest.cpp (554)` as new files over the 500-code-line limit
(`gates-1-feature-check.log`, EXIT=1). The remedy was the tree's own: the bound moved to its own
translation unit (`StemResultRetention.{h,cpp}`) and the regression test to its own binary, and the
surface's released-result checks were written as one-liners. The final code lines are 497
(`StemJobManager.cpp`), 499 (`ControlStemSupport.cpp`), 43 (`StemResultRetention.cpp`), and
`StemJobManagerTest.cpp` is untouched.

## Callers and siblings checked (nothing left behind)

- `StemJobManager::result()` readers: `control::StemSurface::takeResult`
  (`src/core/ControlStemSupport.cpp:311`) and `writeResult` (`:333`) — both now name the released
  case; `gui::StemSplitController::completeJob()` goes through `stem.tracks_create`, i.e. through
  `takeResult`, and never reads a job twice.
- `StemTrackBuilder::createStemTracks` (`src/core/StemTrackBuilder.cpp:51-70`) still validates
  every buffer, so a partially filled result (a backend bug) is refused rather than materialised.
- `stem.tracks_create`'s undo step captures the `StemSet` by value
  (`src/core/ControlCommandsStems.cpp:270-278`), so undo/redo keeps working after the manager has
  given its own references back; the created `SampleClip`s hold the buffers by `shared_ptr`.
- No control command added or changed (`ControlCommandsSnapshot` untouched), no save-format change,
  no src/gui change.
- The store of `StemSurface::m_jobs` (a `JobRecord` per issued job: source path, sizes, submit
  time — ≈100 bytes, no audio) is deliberately NOT dropped: `stem.job_status` and the three
  "was this id issued by this instance" checks would otherwise start answering "no such job" for
  an id that was issued. That residue is bounded by nothing but is audio-free; see "Other findings".

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `memory`: the four commands and codes are in the RED/GREEN block above; `test-13-red-4b.log`
  (EXIT=1, `FAIL! … Actual 8192 / Expected 0`) and `test-14-green-4b.log` (EXIT=0, 4 passed).
- **The test is deterministic.** It uses no clock, no sleep, no seam and no injected timestamp: it
  submits a fixed number of tiny jobs, waits on `jobFinished` counts with `QTRY_VERIFY_WITH_TIMEOUT`
  (a wait for a condition, not for a duration), and the bound decides the outcome. The bound's
  number (16) is written in the test next to the header constant it pins, so moving the policy has
  to move both.
- **The fix is at the cause and complete.** Every caller of `result()` and every sibling of the
  changed code is listed under "Callers and siblings checked": the two result verbs, the track
  builder, the undo step, the GUI controller and the control command that consumes a result. The
  cancelled branch stores partial stems, so it prunes too; the failed branch stores none.
- **No collateral damage.** No save format, project data or command schema changed, so old projects
  load and render as before. No limit rejects a caller: the newest result is never released, and no
  registered consumer comes near the bounds (the whole `Stem*` family plus the raw-socket
  `ControlStemCommands` transcript pass — `test-12-family-final.log`). The first version of this
  fix DID trip a legitimate caller (16 MiB, `test-4-family-stem.log`); that evidence is why the
  bound is what it is, and it is recorded above rather than hidden.
- **Verdict is FIXED, so there is no ALREADY-FIXED or FALSE-POSITIVE claim to show.** The defect was
  present on this branch at the commit the fix is built on: `src/core/StemJobManager.cpp:211`
  (base) inserts a job into `SharedState::jobs` and nothing in the file removes a job or releases
  `Job::stems`; `:523` (base) releases only the input mix. The RED run above is that code in
  action (`test-13-red-4b.log`).
- **Realtime.** Nothing added runs on the audio thread: `pruneStemResults` is called from
  `runJob`'s terminal branches, which execute on `StemJobManager`'s own worker thread, and it takes
  the `QMutex` those branches already hold. No Qt signal is emitted from it.

## Other findings (not fixed here)

- `control::StemSurface::m_jobs` (`src/core/ControlStemSupport.cpp`) keeps one ≈100-byte
  `JobRecord` per job this process ever started. It is audio-free and bounded by user actions, but
  it is unbounded in principle; freeing it needs a distinct "released" state in `stem.job_status`
  so an id does not start answering "no such job" — a wire-visible change, so it is not part of
  this fix.
- `StemJobManager` never removes a `Job` from `SharedState::jobs` at all: the per-job record
  (`QString error`, atomics, token) also stays. Same reasoning and same follow-up.
- Related path with the same pattern, not a defect today: `TaskCenter` already caps its ended-task
  list (`include/TaskCenter.h:111`), which is the precedent this fix follows.
