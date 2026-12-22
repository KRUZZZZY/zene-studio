FIXED

# Cluster new-p12-254-port — cancellation overwritten by a successful or failed result

Ported the accepted `bugs/qwen-new-p12-254` fix (`5a3ba12f80` + `63ae36751b`,
"cancel during conversion publishes Cancelled" / "make cancel win atomically
over a late Success/Failure result") by hand onto the current branch's
`SharedState`-based `StemJobManager`. The bug is REAL on this branch.

## Verdict evidence

- `src/core/StemJobManager.cpp:235-267` (`cancel()`): `cancelRequested` is
  stored to `true` and a running job's state becomes `CancelRequested`, all
  under `state->mutex`.
- Before the fix, the Success branch in `runJob()` took `state->mutex` and
  unconditionally stored `State::Completed` (and `progress = 1.0f`) and emitted
  `jobFinished`, so a cancel that arrived after the backend's final progress
  callback (for example during output conversion) could be overwritten by the
  returning `Success` result. The `Failed` branch in `runJob()` and `failJob()`
  likewise stored `State::Failed` unconditionally.
- The fix reads `job->cancelRequested` and stores the terminal state under the
  same `state->mutex` critical section `cancel()` uses:
  - `src/core/StemJobManager.cpp:551-569` (`commitSuccessfulResult()`, called
    from the Success case at `:693-695`; declared at
    `include/StemSeparation/StemJobManager.h:220-223`): on a concurrent cancel,
    keeps the produced stems, stores `State::Cancelled` and prunes results
    under the lock, emits `jobCancelled` only, and never emits
    `jobProgress(1.0)` or `jobFinished`.
  - `src/core/StemJobManager.cpp:535-546` (`failJob()`): a cancel arriving
    during conversion or before a failure commits makes the job publish
    `Cancelled` / `jobCancelled` instead of `Failed` / `jobFailed`; all failure
    callers use it (missing backend at `:634`, load failure at `:578`,
    provision failure at `:612`, backend `Failed` at `:707-711`).
  - The already-correct sibling paths stay consistent: queued cancellation
    (`:247-267`), pre-worker cancellation (`workerLoop` `:509-523`), loader
    cancellation (`:570-575`), provisioner cancellation (`:607-613`), and the
    backend's own `Status::Cancelled` branch (`:696-706`).
- Signals are still emitted outside `state->mutex`. The manager runs on its
  own worker thread; no audio-thread path is touched, no control command or
  undo step is added, and no data format changes.

## Regression test

`tests/src/core/StemJobManagerCancelTest.cpp` (own binary because
`tests/src/core/StemJobManagerTest.cpp` is at Gate 7's 500-code-line limit;
registered in `tests/CMakeLists.txt:2221-2224`, `tests/all-sources.txt`,
`tests/fork-sources.txt`):

- `ConversionSeparator` (`:46-84`) reports its final progress, sets
  `entered`, then blocks on the `release` atomic before returning `Success`
  (`Outcome::Success`) or `Failed` (`Outcome::Failed`). A `ReleaseOnExit` guard
  (`:96-100`) releases it on every exit path. No sleeps or wall-clock timing
  decide the outcome.
- `testCancelDuringConversionPublishesCancelled()` (`:111-130`) waits until
  `entered` is true, cancels, releases the backend, and requires exactly one
  `jobCancelled`, no `jobFinished`, and state `Cancelled`.
- `testCancelDuringFailedConversionPublishesCancelled()` (`:134-153`) is the
  same for the failure sibling: exactly one `jobCancelled`, no `jobFailed`, and
  state `Cancelled`.

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-254-port.r2/logs`.
`LOGS` below is that directory. Every build/test command was run unpiped and
redirected to the named log; exits are the shell `EXIT=$?` values.

| Phase | Exact command | EXIT | Log / result |
|---|---|---:|---|
| RED build, product patch reversed (`git diff HEAD -- include/StemSeparation/StemJobManager.h src/core/StemJobManager.cpp > $LOGS/fix.patch && git apply -R $LOGS/fix.patch`) | `cmake --build build --target zene StemJobManagerCancelTest -j4 > $LOGS/build-12-red-reversed-final.log 2>&1` | 0 | build-12-red-reversed-final.log |
| RED run | `cd build/tests && ctest -R '^StemJobManagerCancelTest$' --output-on-failure > $LOGS/test-11-red-reversed-final.log 2>&1` | **8** | `testCancelDuringConversionPublishesCancelled()` failed at `:127` (`cancelledSpy.count()` 0, expected 1); `testCancelDuringFailedConversionPublishesCancelled()` failed at `:150` (0, expected 1); 2 passed, 2 failed |
| Restore product patch (`git apply $LOGS/fix.patch`) | | 0 | |
| GREEN build (all header dependants) | `cmake --build build --target zene StemJobManagerCancelTest StemJobManagerTest StemJobLoaderTest StemResultRetentionTest OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > $LOGS/build-13-green-restored-final.log 2>&1` | 0 | build-13-green-restored-final.log |
| GREEN run | `cd build/tests && ctest -R '^StemJobManagerCancelTest$' --output-on-failure > $LOGS/test-12-green-restored-final.log 2>&1` | **0** | 100% tests passed out of 1 |
| Family run | `cd build/tests && ctest -R '^(StemJobManagerTest\|StemJobManagerCancelTest\|StemJobLoaderTest\|StemResultRetentionTest\|OnnxRuntimeStemSeparatorTest\|StemSplitPipelineTest)$' --output-on-failure > $LOGS/test-13-family-final.log 2>&1` | **0** | 6/6 passed (StemJobManagerTest, StemJobManagerCancelTest, StemResultRetentionTest, StemJobLoaderTest, StemSplitPipelineTest, OnnxRuntimeStemSeparatorTest) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-254-port > $LOGS/gate-5-final.log 2>&1` | **0** | all 8 gates PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Notes on iteration logs: `test-1-red.log` through `test-6-newtest-green.log`
and `gate-1.log`–`gate-3.log` belong to earlier drafts (first inline tests in
`StemJobManagerTest.cpp`, which is at the 500-line limit, then inlining the
success branch in `runJob()`, which the complexity gate rejected as CCN 12 in
`gate-4-final.log`). The final source extracts the success commit into
`commitSuccessfulResult()` so `runJob()` stays under CCN 10; `gate-5-final.log`
is the final all-PASS run. `build-6-newtest-green.log` (EXIT=2) was only the
missing new target before `cmake --build build --target rebuild_cache` (EXIT=0)
refreshed the lane build tree; `configure-1.log` (EXIT=97) is the bunny guard
refusing lane-side configure.

## Self-check

- **Verdict REAL / FIXED evidence:** cited above at
  `src/core/StemJobManager.cpp:235-267`, `:535-546`, `:551-569` and
  `:693-711`; the pre-fix behavior was observed by the RED run
  (`test-11-red-reversed-final.log`, EXIT=8).
- **Test fails without product change and passes with it:** the product-only
  patch (`include/StemSeparation/StemJobManager.h` and
  `src/core/StemJobManager.cpp`) was reversed (`git apply -R fix.patch`,
  EXIT=0), rebuilt (`build-12`, EXIT=0), and run (`test-11`, EXIT=8: both new
  tests fail with `cancelledSpy.count()` 0 vs 1); restored (`git apply
  fix.patch`, EXIT=0), rebuilt (`build-13`, EXIT=0), and run (`test-12`,
  EXIT=0).
- **Deterministic, no timing/sleeps/races in the test:** the fake separator
  blocks on `release` after setting `entered`; the test cancels only after
  `QTRY_VERIFY_WITH_TIMEOUT(entered.load(), ...)`, then sets `release`.
  `QTRY` only drives queued Qt signal delivery from the worker; it does not
  decide a race. `ReleaseOnExit` prevents a hung worker on early assertion
  failure.
- **Cause and completeness:** `cancel()` sets the flag under `state->mutex`;
  both terminal-commit siblings (`commitSuccessfulResult` and `failJob` for
  every Failed path) now read the flag/store state under that same mutex. The
  backend's own `Cancelled` branch, queued/pre-worker cancel, loader cancel
  and provisioner cancel were checked and remain consistent; exactly one
  terminal signal is emitted. No new limits or checks were added.
- **No collateral damage:** stems from a cancelled conversion are retained and
  pruned like the existing backend-`Cancelled` branch (`:696-706`), error/result
  retention behavior for normal success and failure is unchanged, and all 6
  stem-related family tests pass (`test-13-family-final.log`, EXIT=0). No
  project/save format changes.
- **Realtime/undo/commands:** all changes are in `StemJobManager`'s worker/
  terminal-state code and tests; nothing added runs on the audio thread, no
  control command or undo step was added, and no lock is held across signal
  emission.
- **Registration/gates:** new test binary registered in `tests/CMakeLists.txt`;
  new test source registered in `tests/all-sources.txt` and
  `tests/fork-sources.txt` (staged before the gate so the recipe includes it);
  this report registered in `tests/fork-sources.txt`. `feature_check.py` all 8
  gates PASS (`gate-5-final.log`, EXIT=0). No gate limit or baseline was
  touched.

## Files committed

- `include/StemSeparation/StemJobManager.h`
- `src/core/StemJobManager.cpp`
- `tests/src/core/StemJobManagerCancelTest.cpp`
- `tests/CMakeLists.txt`
- `tests/all-sources.txt`
- `tests/fork-sources.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p12-254-port.md`
