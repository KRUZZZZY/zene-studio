FIXED

Cluster new-p16-240 — fetching with a missing explicit model path reported success
without making the model available.

## Verdict evidence (REAL)

- `src/core/StemModelStore.cpp:254-283` — `fetchDefaultModelIfMissing()` (before this change:
  `:254-269`) returned early only when `defaultModelUsable()` was true, then downloaded the pinned
  spec into `defaultModelDir()` and reported its result. `defaultModelUsable()`
  (`src/core/StemModelStore.cpp:58-72`) answers `isModelPresent(LMMS_STEM_MODEL)` whenever the
  override is set, so a *missing* override made it false; the download then went to the managed
  directory while `defaultModelPath()` (`src/core/StemModelStore.cpp:123-131`) still returned the
  missing override — the only path both backends open
  (`src/core/ExternalProcessStemSeparator.cpp:213`, `src/core/OnnxRuntimeStemSeparator.cpp:192`).
- The documented contract already forbids that fetch: `doc/STEM-SPLIT.md:461-467` — "Fetched on
  first use: ... Nothing is fetched when `LMMS_STEM_MODEL` names a file (that path is the
  operator's)", and the sibling gate `StemModelStore::canFetchDefaultModel()`
  (`src/core/StemModelStore.cpp:238-249`) returns false for *any* non-empty `LMMS_STEM_MODEL`,
  present or not. `fetchDefaultModelIfMissing()` did not implement that policy.
- Reachable through the shipped first-use path: `ControlStemSupport.cpp:140` installs
  `fetchDefaultModelIfMissing` as the job manager's provisioner; `StemJobManager::provisionModel`
  (`src/core/StemJobManager.cpp:583-612`) calls it for every job and treats `true` as "the model is
  there", then `separate()` fails on `isModelPresent(defaultModelPath())`. The control surface
  guards `stem.job_start` in front of that (`ControlStemSupport.cpp:211`, via `available()` and
  `fetchable()`/`canFetchDefaultModel()` at `:395`), which is why the bug is not loud in the GUI —
  but the store's own API answered success for a model that was never installed, and the manager's
  `setModelProvisioner` is public surface.
- Not ALREADY-FIXED: `git log -S'LMMS_STEM_MODEL' -- src/core/StemModelStore.cpp` names exactly
  two commits, `6a79d0c36a` (owner decision 14, the first-use fetch) and `234e13aae0` (the corrupt
  model repair); both put the override check in `canFetchDefaultModel()` only, and the fetch
  function never consulted it. The RED run below exercises that pre-fix text.

## Fix (cause, smallest)

- `src/core/StemModelStore.cpp:261-274` — after the `defaultModelUsable()` early return,
  `fetchDefaultModelIfMissing()` refuses when `LMMS_STEM_MODEL` is set, setting an error that names
  that path and says nothing is downloaded over it. The refusal comes before `download()`, so no
  transfer, no `mkpath`, no partial file. `canFetchDefaultModel()` needed no change: the two now
  state the same policy.
- `include/StemSeparation/StemModelStore.h:80-87` — the declaration's contract comment says the
  same thing (header and definition changed together; every target that includes the header was
  rebuilt: `zene`, `StemModelStoreTest`, `StemJobManagerTest`, `StemSplitPipelineTest` and the ten
  family targets below).

Callers and siblings checked:
- `ControlStemSupport.cpp:140` (provisioner) → a job that reaches provisioning in that state now
  fails with the explicit-path sentence (`src/core/StemJobManager.cpp:606-610` `failJob`) instead of
  downloading 166 MB and failing in `separate()`.
- `ControlStemSupport.cpp:395` `fetchable()` → `canFetchDefaultModel()`, unchanged and consistent.
- `ControlStemModel.cpp:109-166` `stem.model_download` — an explicit download with its own
  destination that reports the path it wrote; it never claimed the model was available at
  `defaultModelPath()`, so it keeps its behaviour (see Other findings).
- `StemModelStore::download()` (`src/core/StemModelStore.cpp:404-480`) unchanged: its callers
  (`stem.model_download`, tests) still download explicitly.

## Regression test (RED first)

`tests/src/core/StemModelStoreTest.cpp:425-475` —
`testAMissingExplicitModelPathIsNeverFetchedOver()`. It sets `LMMS_STEM_MODEL` to a path that does
not exist and `LMMS_STEM_MODEL_DIR` to a directory that cannot be created (its parent is a regular
file), then requires: the fetch returns false; the error names `LMMS_STEM_MODEL` and the explicit
path; the managed directory was never created; and `canFetchDefaultModel()` agrees. No network, no
timing, no sleeps: the uncreatable directory makes the pre-fix code fail at `mkpath()`
deterministically, so the RED evidence is the refusal *reason*, not a transfer that might succeed
on a networked box.

Test matrix (paths checked, and where they are covered):
- normal path — present override: returns true at once, never overwritten
  (`testAnExplicitModelPathIsTakenAtFaceValue`, still green). Present default model: returns true at
  once (`testACorruptDefaultModelIsNotPresentAndStaysFetchable` half, and `canFetchDefaultModel`).
- failure path — missing/empty override: refused with its path (new test). Default model absent and
  no override: `download()` unchanged (its own tests below).
- exhaustion / cancel — the `cancel` flag reaches `download()` exactly as before; the in-flight
  download cases (`testConcurrentDownloadsDoNotClobberAPartialFileInFlight`,
  `testConcurrentSuccessfulDownloadsLeaveNoStagingFile`, `testDownloadRenameLoserReportsSuccess…`)
  still pass.
- reconfiguration — override unset: `defaultModelDir()`/`defaultModelPath()` resolution unchanged;
  offline still refuses (`testACorruptDefaultModelIsNotPresentAndStaysFetchable`).
- audio thread — `StemModelStore` is blocking file/network I/O with no audio-thread caller
  (`include/StemSeparation/StemModelStore.h:85-87` says "call it from a worker thread"); the new
  branch adds one environment read and one `QString` error, on the job worker, never in process or
  render code.
- supported platforms — `qEnvironmentVariable` (Qt 5.5+), `QTemporaryDir`, `QFileInfo`; no
  platform-specific API, no Qt-6-only call in the added lines.

## Commands and exit codes (all logs in
/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-240.r1/logs)

| Step | Command | EXIT | Result |
| --- | --- | --- | --- |
| RED build (test added, no fix) | `cmake --build build --target zene StemModelStoreTest -j4` (`build-1-red.log`) | 0 | built |
| RED run | `ctest -R '^StemModelStoreTest$' --output-on-failure` in `build/tests` (`test-1-red.log`) | 8 | `FAIL!  : StemModelStoreTest::testAMissingExplicitModelPathIsNeverFetchedOver() 'error.contains(QStringLiteral("LMMS_STEM_MODEL"))' returned FALSE. (the refusal must name the explicit path it will not download over, got: Cannot create model directory …/not-a-directory/models)`, `Totals: 22 passed, 1 failed, 0 skipped` |
| GREEN build (fix + header) | `cmake --build build --target zene StemModelStoreTest StemJobManagerTest StemSplitPipelineTest -j4` (`build-2-green.log`) | 0 | built |
| GREEN run | `ctest -R '^StemModelStoreTest$' --output-on-failure` (`test-2-green.log`) | 0 | `1/1 Test #694: StemModelStoreTest … Passed` |
| Family binaries | `cmake --build build --target StemExportTest ControlStemExportTest StemJobLoaderTest StemQualityTest StemSplitMenuTest StemSplitBackgroundTest ControlStemWavTest StemPythonDiscoveryTest StemPythonDiscoveryServiceTest OnnxRuntimeStemSeparatorTest -j4` (`build-3-stem-family.log`) | 0 | built (the first family run, `test-3-stem-family.log` EXIT=8, was ten `***Not Run` entries for binaries that simply had not been built) |
| Family run | `ctest -R 'Stem' --output-on-failure` (`test-4-stem-family.log`) | 0 | `100% tests passed out of 17`; 15 passed, 2 pre-existing skips (`ControlStemCommands`, `StemQualityBench`), including `#694 StemModelStoreTest … Passed 4.60 sec` |
| 4b patch | `git diff -- src/core/StemModelStore.cpp include/StemSeparation/StemModelStore.h > …/logs/fix.patch` | 0 | 44-line patch |
| 4b reverse | `git apply -R …/logs/fix.patch` | 0 | product change removed, test kept |
| 4b RED build | `cmake --build build --target zene StemModelStoreTest -j4` (`build-4-reverted.log`) | 0 | built |
| 4b RED run | `ctest -R '^StemModelStoreTest$' --output-on-failure` (`test-5-reverted.log`) | 8 | `FAIL!  : …testAMissingExplicitModelPathIsNeverFetchedOver() 'error.contains(QStringLiteral("LMMS_STEM_MODEL"))' returned FALSE. (… got: Cannot create model directory …)`, `Totals: 22 passed, 1 failed, 0 skipped` |
| 4b restore | `git apply …/logs/fix.patch` | 0 | product change back |
| 4b GREEN build | `cmake --build build --target zene StemModelStoreTest -j4` (`build-5-restored.log`) | 0 | built |
| 4b GREEN run | `ctest -R '^StemModelStoreTest$' --output-on-failure` (`test-6-restored.log`) | 0 | `1/1 Test #694: StemModelStoreTest … Passed` |
| Gate (as shipped) | `python3 …/qwen/feature_check.py <worktree>` (`gate-1-feature-check.log`) | 1 | `FAIL complexity — the gate itself failed (exit 2, no REGRESSION line)`; `build/feature-check/complexity.log`: `complexity-gate: lizard is not installed — run: pip install lizard`. Nothing in this change; the machine lacks the gate's tool and the sandbox mounts `~/.local` read-only (`pip install --user …`: `OSError: [Errno 30] Read-only file system: '/home/kruzzzzy/.local/lib'`, `pip-lizard.log`) |
| Gate (with lizard) | `PYTHONPATH=/home/kruzzzzy/.cache/zene-tmp/pylib python3 …/qwen/feature_check.py <worktree>` (`gate-2-feature-check-with-lizard.log`) | 0 | `RESULT: PASS`; all eight gates PASS (`complexity`: "no new item in your files", `file-length`: same), lizard 1.26.1 installed with `pip install --target …/pylib lizard` (`pip-lizard.log` EXIT=0) |
| Final committed run | `ctest -R '^StemModelStoreTest$' --output-on-failure` in `build/tests` on the committed tree (`test-7-final-committed.log`) | 0 | `1/1 Test #694: StemModelStoreTest … Passed` |
| Pre-submit check | `PYTHONPATH=/home/kruzzzzy/.cache/zene-tmp/pylib python3 …/qwen/submit_check.py <worktree> new-p16-240` (`submit-1.log`) | 0 | `RESULT: PASS - submit`, no FAIL left |

Files committed: `src/core/StemModelStore.cpp`, `include/StemSeparation/StemModelStore.h`,
`tests/src/core/StemModelStoreTest.cpp`, `docs/qwen-fixes-2026-10/cluster-new-p16-240.md` (the report is
a second commit on top of the tested product commit `1d0b052164`, since the final runs cited below
came after it). All four
are already registered (`tests/fork-sources.txt`), no new product file, so no list change was
needed; the `fork-sources` and `all-sources-reproduce` gates confirm it.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted only the two product files (`git apply -R …/logs/fix.patch`, EXIT 0), rebuilt
  (`build-4-reverted.log`, EXIT 0), `ctest -R '^StemModelStoreTest$'` in `build/tests`
  (`test-5-reverted.log`, **EXIT 8**), failing assertion quoted above. Restored (`git apply
  …/logs/fix.patch`, EXIT 0), rebuilt (`build-5-restored.log`, EXIT 0), reran
  (`test-6-restored.log`, **EXIT 0**, 1/1 passed). The same test also failed before the fix when it
  was first written (`test-1-red.log`, EXIT 8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No clock, sleep, thread or
  socket in the new case. Its inputs are fixed: a `QTemporaryDir`, a regular file named
  `not-a-directory` standing where the managed directory would be, `LMMS_STEM_MODEL` pointing at a
  non-existent `operator.onnx`, and `LMMS_STEM_OFFLINE` unset (`QVERIFY(!isOffline())`). The
  pre-fix code therefore stops at `download()`'s `mkpath()` refusal
  (`src/core/StemModelStore.cpp:422-427`) instead of a network transfer, which is why the RED run is
  the same on a networked or an offline box. The seam is the store's own documented API plus the
  environment variables it reads; no production hook was added.
- **The fix is at the cause and complete: every caller and sibling was checked.** Callers of
  `fetchDefaultModelIfMissing`: `ControlStemSupport.cpp:140` (provisioner, error now surfaces as a
  failed job at `src/core/StemJobManager.cpp:606-610`); tests. Siblings of the policy: `canFetchDefaultModel()`
  (`src/core/StemModelStore.cpp:238-249`), `fetchable()` (`ControlStemSupport.cpp:395`), and
  `download()` (`src/core/StemModelStore.cpp:404-480`) — all now agree that an explicit override is
  never fetched over; `download()` itself keeps its documented behaviour for explicit callers.
  Header comment and definition changed together, and every target including the header was
  rebuilt.
- **No collateral damage.** Old projects and saved data never enter this code (no serialisation
  touches `StemModelStore`). The check is on an environment variable only, so it cannot reject a
  caller that legitimately exceeds a limit — with `LMMS_STEM_MODEL` unset the fetch path is
  byte-identical to before (`download(spec, defaultModelDir(), …)`), and with it set to a *present*
  non-empty file the function still returns true at the unchanged early return, which
  `testAnExplicitModelPathIsTakenAtFaceValue` proves. The full stem family (17 tests, 15 run) passes.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED with the pre-fix code and
  the RED run as evidence (above).
- **Undo, commands, realtime.** No command was added or changed, so no reversibility class changed
  and the ControlCommandsSnapshot canary is untouched; nothing here is undoable state (the model
  cache is not project data). The new code runs on the job worker only, allocates one `QString` for
  the error, and never in `process`/`render`/play-handle code — no lock, wait, log or signal added.
- **GUI.** No GUI file changed: the refusal reaches the GUI through the existing job-failure path
  (`StemSplitController` polls `stem.job_status`), so no screenshot or GUI harness run applies to
  this fix.

## Other findings

- `src/core/StemModelStore.cpp:422-427` (`download()`'s "Cannot create model directory") is what a
  missing/empty `LMMS_STEM_MODEL` used to be answered with when the managed directory was not
  writable — the misleading report this fix removes for the first-use path.
- `control::stemModelDownload` (`src/core/ControlStemModel.cpp:109-166`) still downloads into
  `defaultModelDir()` when `LMMS_STEM_MODEL` is set, because it is an explicit request with its own
  destination and it reports that destination. Not changed here: it does not claim the model is
  available at the operator's path.
- The complexity gate cannot run in this sandbox as shipped (no `lizard`, read-only `~/.local`).
  It was run with lizard 1.26.1 on `PYTHONPATH` from a writable cache; all eight gates PASS.
- `ControlStemCommands` and `StemQualityBench` in the `ctest -R 'Stem'` family are pre-existing
  skips, unrelated to this change.
