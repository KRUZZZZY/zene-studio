FIXED

# Cluster 4092 — Stem availability stays true after the model disappears

## Verdict
REAL bug, fixed. A successful availability probe was remembered for the life
of the process, so a later `stem.get_state` could report
`available: true` beside a freshly-read `model_present: false`, and
`stem.job_start` passed the availability gate for a backend that could no
longer run.

## Evidence (code seen this session)
- Before the fix, `src/core/ControlStemSupport.cpp:151-162`:
  `if (m_available) { return true; }` short-circuited every later call, and a
  successful probe set `m_available = true` permanently. The header contract
  at `include/ControlStemSupport.h:108-112` (pre-fix) explicitly documented
  the remembered probe ("THE PROBE IS REMEMBERED WHEN IT SUCCEEDS").
- `stateObject()` in the same file read presence fresh
  (`isModelPresent(modelPath)` at `:177`) while `available` came from the
  cache — the contradiction the finding describes.
- `start()` gated on `available(&reason)` at `:211`, so the stale cache also
  let `stem.job_start` proceed.
- Both probe arms are cheap to re-run: the ONNX arm is
  `isModelPresent` (a `QFileInfo` stat, `src/core/StemModelStore.cpp:136-155`);
  the external arm is `discoveredPython()` (cached and key-invalidated by
  `forgetIfKeyChanged`, `src/core/StemPythonDiscovery.cpp:319-331`) plus
  `isAvailable()` (stat-based, `src/core/ExternalProcessStemSeparator.cpp:196-219`).
  No process spawn is on the per-call path.

## Fix
- `src/core/ControlStemSupport.cpp:155-164`: `available()` now re-runs
  `probe()` on every call; the `m_available` member and its setter are gone.
- Contract comments updated to match in
  `src/core/ControlStemSupport.cpp:145-154` and
  `include/ControlStemSupport.h:108-115`.

Callers checked for consistency (both arms of the same gate):
- `stateObject()` (`:166-198`) — now `available` and `model_present` can
  never contradict.
- `start()` (`:201-217`) — `stem.job_start` re-checks availability per call;
  the `fetchable()` bypass for a fetchable absent model is untouched (a
  first job still fetches on the worker, owner decision 14).
- The job worker still re-validates at run time (`provisionModel`,
  `src/core/StemJobManager.cpp:583-612`; each backend's `separate()` checks
  its model), so a job queued just before a deletion fails typed on the
  worker rather than succeeding — unchanged behaviour, now actually reached.
- GUI path unchanged in shape: `StemSplitController::ensureBackendReady`
  (`src/gui/StemSplitController.cpp:180-213`) reads `stem.get_state` the same
  way and now gets a live answer.

No new control commands, nothing on the audio thread (these handlers run on
the application thread per `include/ControlStemSupport.h:34-40`), no undo or
project-data change, no saved-data impact.

## Regression test
`StemModelStoreTest::testAvailabilityDropsWhenTheModelDisappears`
(`tests/src/core/StemModelStoreTest.cpp`, appended at the end of the class).
It copies the committed stub model to a temp dir, points `LMMS_STEM_MODEL`
at it, sets `LMMS_STEM_OFFLINE=1` (so a missing model refuses instead of
fetching), asserts `stemState()` reports available, deletes the model, and
asserts the next `stemState()` reports `available: false` with a reason and
that `stemStartJob` refuses with EXACTLY that reason
(`QCOMPARE(error, gone.value("error").toString())` at `:785`) without
queueing a job — so a malformed-source refusal cannot satisfy the
job-start assertion. No clocks, no sleeps — the filesystem state is the
synchronisation.

Host choice: a new test target cannot enter this lane's build tree
(configuring is refused by bunny-guard, exit 97 — see
`docs/qwen-fixes-2026-10/cluster-new-p20-1-port.md:61-72`), and hosting the
test in `StemSplitPipelineTest` poisons that binary: the stem surface and
its backend are process-wide singletons (the backend resolves its model path
at construction), so constructing the surface under a temp model makes the
later GUI-split tests run against a deleted file. `StemModelStoreTest` is
the one stem binary that never touches the surface, so the pin lives there.

## Commands and EXIT codes (all from this session)
- RED (test only, no fix): build `StemModelStoreTest` EXIT=0
  (`logs/build-6.log`); run
  `./StemModelStoreTest testAvailabilityDropsWhenTheModelDisappears` EXIT=1
  — `FAIL! ... '!gone.value("available").toBool()' returned FALSE`
  (`logs/test-red-1.log`).
- GREEN (with fix): rebuild EXIT=0 (`logs/build-7.log`); same run EXIT=0,
  `PASS ... testAvailabilityDropsWhenTheModelDisappears`
  (`logs/test-green-1.log`).
- Step 4b proof: `git diff -- src/core/ControlStemSupport.cpp
  include/ControlStemSupport.h > logs/fix.patch` EXIT=0;
  `git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0
  (`logs/build-10.log`); test EXIT=1 (`logs/test-4b-red.log`);
  `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (`logs/build-11.log`);
  test EXIT=0 (`logs/test-4b-green.log`).
- Family: `ctest -R Stem` from `build/tests` EXIT=0 — 18/18 passed
  (`logs/test-stem-family-2.log`). (First family run showed 7 "Not Run"
  because those binaries were not built in this tree; after building them,
  all 18 pass, including `StemSplitPipelineTest`, `ControlStemCommands`,
  `ControlStemExportVerb`, `StemAvailabilityDocsGate`.)
- `zene` rebuilt with the header change EXIT=0 (`logs/build-8.log`).
- Gates: `feature_check.py` EXIT=0, RESULT: PASS, no FAIL
  (`logs/feature-check-1.log`).
- Round 2 (reviewer "test-proves-nothing" on the job-start assertion):
  commit `e622123805` ("qa-fix(4092): verify job refusal reason") adds the
  exact-error `QCOMPARE` above; this round re-verified the full cycle with
  it in a fresh log folder (`4092.r2/logs`): build EXIT=0
  (`build-1.log`); test with the fix EXIT=0 (`test-green-r2.log`);
  `git diff be86a89e2f HEAD -- src/core/ControlStemSupport.cpp
  include/ControlStemSupport.h > fix.patch` EXIT=0; `git apply -R` EXIT=0;
  rebuild EXIT=0 (`build-2.log`); test EXIT=1 — RED
  (`test-red-r2.log`); `git apply` EXIT=0; rebuild EXIT=0 (`build-3.log`);
  test EXIT=0 — GREEN (`test-green2-r2.log`); `feature_check.py` EXIT=0,
  RESULT: PASS (`feature-check-r2.log`); `submit_check.py` RESULT: PASS
  (`submit-check-r2.log`).
- Interference check during development: the same test hosted in
  `StemSplitPipelineTest` made `testGuiSplitSharesTheRegisteredCommandAndIsOneUndoStep`
  and `controllerUsesClipSnapshotAfterSourceClipIsDeleted` fail (track
  counts 5 vs 9, 6 vs 10); baseline without the test passed EXIT=0
  (`logs/test-baseline.log`), the GUI test alone passed EXIT=0
  (`logs/test-gui-alone.log`), and the pair failed EXIT=2
  (`logs/test-pair.log`) — the evidence for the singleton-poisoning
  mechanism above. The final host passes the whole suite.

## Self-check
- REAL with evidence: pre-fix cache at `ControlStemSupport.cpp:151-162`,
  fresh `model_present` at `:177`, gate at `:211`; RED run reproduced the
  contradiction (`available` stayed true) with exit 1.
- Regression test fails without the fix and passes with it (4b above, exits
  1 and 0; re-proven in round 2 with the strengthened exact-error
  assertion, `test-red-r2.log` EXIT=1 / `test-green2-r2.log` EXIT=0).
- The test is deterministic: no skips added (`QSKIP`/`QEXPECT_FAIL` absent
  from the new test), no sleeps, no wall-clock reads. Its only inputs are
  injected values: a temp-dir model copy named by `LMMS_STEM_MODEL`, the
  committed stub onnx fixture, and `LMMS_STEM_OFFLINE=1` to pin the
  not-fetchable branch; the filesystem state (file present, then
  `QFile::remove`) is the synchronisation.
- Fix at the cause, both backends covered (the cache sat above `probe()`,
  shared by both arms); both callers of `available()` (`stateObject`,
  `start`) consistent; `fetchable()` behaviour unchanged.
- No collateral: full stem family 18/18; no schema, command-id,
  reversibility, or saved-data change; no limit or check added, so nothing
  new can reject a legitimate caller; no audio-thread work touched.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE, so no contract
  citation is owed for that item.
- Registration: no new product files (deleted the abandoned
  `StemAvailabilityTest.cpp` draft before it was ever a target); the test
  lives in an existing registered file. Gates PASS (above).

## Other findings
- The same construction-time caching exists one layer down and is out of
  scope here: the surface's backend resolves its model path once at
  construction (`OnnxRuntimeStemSeparator.cpp:191-194`,
  `ExternalProcessStemSeparator.cpp:147`), so changing `LMMS_STEM_MODEL`
  mid-process never re-points a running instance's backend. After this fix
  the *availability answer* tracks the store's current path, but inference
  still uses the path captured at first use. Not changed: it is a separate
  design question (the surface also pins its backend name at construction),
  and no caller in this tree mutates the env var after first use.
