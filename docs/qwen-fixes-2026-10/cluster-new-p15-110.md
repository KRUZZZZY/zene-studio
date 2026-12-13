FIXED

# new-p15-110: The job's render count includes unrelated renders

## Verdict evidence (REAL, fixed)

The job derived its count from a delta of the process-wide counter over its
nested-event-loop wait, so any other render starting in that window was
misattributed to the job:

- `src/core/MasteringJob.cpp:331` (pre-fix): `const int rendersBefore = ProjectRenderer::renderCount();`
- `src/core/MasteringJob.cpp:333` (pre-fix): `loop.exec();` — nested loop, other events run
- `src/core/MasteringJob.cpp:335` (pre-fix): `m_renderCount += ProjectRenderer::renderCount() - rendersBefore;`
- `src/core/ProjectRenderer.cpp:54,293` (pre-fix): one process-wide `std::atomic<int> s_renderCount`, incremented in every `ProjectRenderer::run()`
- `include/ProjectRenderer.h:79` (pre-fix): documented as "across every instance" — explicitly not per-job
- `include/MasteringJob.h:167-169`: the violated contract, "Project renders performed by this job"

## Fix (per-instance attribution, capture before destruction)

- `include/ProjectRenderer.h` + `src/core/ProjectRenderer.cpp:294`: a new
  per-instance atomic `m_renderRunCount`, incremented once in `run()` next to
  (not instead of) the process-wide counter, exposed as `runCount()`. One
  relaxed `fetch_add` on the render thread — no allocation, lock or logging
  added to the render/realtime path. A renderer whose `run()` never ran
  (not ready, refused) keeps 0.
- `include/RenderManager.h` + `src/core/RenderManager.cpp:65-78`:
  `RenderManager::renderCount()` accumulates each finished renderer's
  `runCount()`, captured in `renderNextTrack()` before `m_activeRenderer.reset()`
  destroys it (the same point that already captures `hasWriteError()`).
  Accumulation is across the whole queue, so `renderTracks()`/`exportStems()`
  count every queued render, not the last one.
- `src/core/MasteringJob.cpp` (`renderSourceMix`): the snapshot/delta global
  computation is replaced by `m_renderCount += manager.renderCount()` after
  the wait. The per-run reset `m_renderCount = 0` at `run()` entry (the
  earlier new-p10-222 reuse fix) is preserved, and the fresh manager per run
  starts its captured count at 0.
- `src/core/MasteringReport.cpp:162-164`: comment updated to state the count
  is the job's own manager's captured per-renderer runs. The published value
  (`render_count` JSON, console line), the process-wide
  `ProjectRenderer::renderCount()`/`resetRenderCount()` instrumentation, and
  all render behaviour are unchanged. `renderCount` is not serialized into
  projects (report-only), so no project-format impact.

Out of scope, stated plainly: this does not make concurrent full renders
safe. Two `RenderManager` renders still share the one audio device
(`src/core/RenderManager.cpp:45,50` store/restore; `AudioEngine::doSetAudioDevice`
deletes the previous device at `src/core/AudioEngine.cpp:1466`), Song export
state and the sample rate. The counting is now correctly attributed; the
concurrent-render interference is a pre-existing separate hazard.

## Regression test

`tests/src/core/MasteringTest.cpp::unrelatedRenderDuringJobIsNotCountedAsJobsRender`
(next to `reusingJobReportsOnlyTheCurrentRunRenderCount`), with the starter
in `tests/src/core/MasteringTestSupport.h::runForeignRenderDuringWait`
(the report-row helpers moved there unchanged so `MasteringTest.cpp` stays
under the 500-code-line gate: 486 now).

The foreign renderer is started on a zero `QTimer` delivered inside the
job's nested event loop and waited to completion inside that handler, so its
`run()` increment lands deterministically inside the job's wait window —
no sleep, no wall-clock timing. It is started directly on its own thread,
bypassing the audio-device swap a second `RenderManager` would perform
(the unsupported concurrent-render hazard above); the process-wide counter
increment in `run()` — the shared state under test — is identical.
Asserts: job run succeeds, 1 report, `job.renderCount()==1`,
`ProjectRenderer::renderCount()==2`.

RED without the fix (final restructured test, logs/test-7.log):

```
FAIL!  : MasteringTest::unrelatedRenderDuringJobIsNotCountedAsJobsRender() Compared values are not the same
   Actual   (job.renderCount()): 2
   Expected (1)                : 1
   Loc: [../../tests/src/core/MasteringTest.cpp(255)]
Totals: 19 passed, 1 failed, 0 skipped
```

GREEN with the fix (logs/test-8.log): `MasteringTest` passed, exit 0,
including the pre-existing `oneRenderFeedsEveryCandidate` (job==1 and
global==1) and `reusingJobReportsOnlyTheCurrentRunRenderCount`
(job==1, global==2 after two runs). Sibling family `StemExportTest`
(queued `RenderManager` renders) also passed (logs/test-5.log, exit 0);
`zene` rebuilt (logs/build-8.log, exit 0).

## Commands run (worktree root unless noted; logs in the run's logs folder)

| # | command | EXIT |
|---|---------|------|
| 1 | `cmake --build build --target MasteringTest -j4` (RED build, logs/build-1.log) | 0 |
| 2 | `ctest -R '^MasteringTest$' --output-on-failure` from `build/tests` (logs/test-1.log) | 8 (new slot FAIL: job==2) |
| 3 | `cmake --build build --target MasteringTest zene -j4` (logs/build-2.log) | 0 |
| 4 | `ctest -R '^MasteringTest$' --output-on-failure` (logs/test-2.log) | 0 |
| 5 | `git diff -- <6 product files> > logs/fix.patch && git apply -R logs/fix.patch` (first 4b) | 0 / 0 |
| 6 | rebuild `MasteringTest` (logs/build-3.log) + ctest (logs/test-3.log) | 0 / 8 |
| 7 | `git apply logs/fix.patch`, rebuild `MasteringTest zene` (logs/build-4.log) + ctest (logs/test-4.log) | 0 / 0 / 0 |
| 8 | build `StemExportTest` (logs/build-5.log) + ctest `-R '^StemExportTest$'` (logs/test-5.log) | 0 / 0 |
| 9 | `feature_check.py` (logs/feature-check-1.log) | 1 (file-length: MasteringTest.cpp 523 code lines) |
| 10 | after moving helpers to MasteringTestSupport.h: rebuild (logs/build-6.log) + ctest (logs/test-6.log) | 0 / 0 |
| 11 | final 4b: regenerate fix.patch, `git apply -R` (0), rebuild (logs/build-7.log, 0), ctest (logs/test-7.log) | 8 (job==2 FAIL) |
| 12 | `git apply logs/fix.patch` (0), rebuild `MasteringTest zene` (logs/build-8.log, 0), ctest (logs/test-8.log) | 0 |
| 13 | `python3 .../feature_check.py <worktree>` (logs/feature-check-2.log) | 0 (all 8 gates PASS) |

## Self-check

- ALREADY-FIXED / FALSE-POSITIVE evidence ask: not applicable — verdict is
  FIXED on a REAL defect (pre-fix code cited above; RED job==2 observed).
- Deterministic test, no sleeps/races: the foreign render is triggered by a
  zero timer inside the job's own event loop and joined (`QThread::wait`)
  inside that handler before the job's wait can end, so its counter
  increment is inside the snapshot window by construction (evidence:
  RED job==2 on unmodified product, logs/test-1.log and logs/test-7.log).
  TSan note: local TSan does not run on this box (per brief); the new
  counter is a single relaxed atomic incremented only on the render thread
  and read only after `finished()` through the manager capture, the same
  synchronisation shape as the pre-existing `m_writeFailed`/`hasWriteError()`.
- No other callers broken: `RenderManager::renderCount()` is additive;
  `renderTracks()`/`exportStems()` queues accumulate per finished renderer
  (StemExportTest PASS); `main.cpp`'s mastering CLI reads `job.renderCount()`
  unchanged in signature; the process-wide counter semantics are untouched
  (oneRenderFeedsEveryCandidate and the report-document test still pass).
- Realtime/undo/commands: no allocation/lock/log added on any audio or
  render path beyond one relaxed atomic increment beside the existing one;
  no control commands added; no undo or project-format surface touched
  (renderCount is report-only JSON).
- Registration: inherited files `include/ProjectRenderer.h`,
  `src/core/ProjectRenderer.cpp`, `include/RenderManager.h`,
  `src/core/RenderManager.cpp` gained new-p15-110 entries in
  `tests/upstream-modifications.txt` (same commit, file ends with newline);
  fork-added `MasteringJob`/`MasteringReport` needed no entry. Gates:
  fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length all
  PASS (logs/feature-check-2.log, exit 0).
- Not-ready renderer path: contributes 0 because `runCount()` is only
  incremented in `run()`, which a not-ready renderer never reaches
  (`RenderManager::render` else-branch captures 0 via the same
  `renderNextTrack()` capture); no naive post-loop increment was used.

## Other findings

- Concurrent full renders via two `RenderManager`s remain unsafe for
  reasons unrelated to counting (shared audio-device swap deletes the
  running render's file device, shared Song export position). Not fixed
  here, per scope; noted in the test comment.
