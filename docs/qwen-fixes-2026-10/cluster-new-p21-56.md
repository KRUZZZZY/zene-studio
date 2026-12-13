FIXED

# Cluster new-p21-56: queueBounceImpl used job after std::move

new-p21-56: FIXED

## The finding

`queueBounceImpl` (`src/core/ControlCommandsRenderBounce.cpp`, historically :509) moved the job into
`RenderQueue::add` and, in the failure branch, called `BounceInPlace::discardPreparedRender(&job.bounce)` on the
moved-from caller object. `RenderQueue::add(RenderJob job)` (`include/RenderQueue.h:117`) takes the job by value,
so on the full-queue refusal (`src/core/RenderQueue.cpp:338`) the parameter holding the real `PreparedRender` is
destroyed when `add` returns - before the caller resumes. The caller's discard saw a moved-from shell
(`BounceOutputs.cpp:141` removes `stagedPath` only when `!installed`; on a moved-from `PreparedRender` the
`shared_ptr<QTemporaryDir> scratch` is null and the `QString` paths are moved-from), so it could not reach the
moved-to state. The defect was latent: the early capacity check at `ControlCommandsRenderBounce.cpp:488` catches a
full queue first, so the `:506` path needs the queue to fill between the check and `add()`. The leak was masked
because `~QTemporaryDir` removed the scratch dir, but the staged `.part` file beside the destination
(`BounceInPlace.cpp:387`) is outside the scratch dir, so a pre-existing staged file would orphan.

## Verdict: REAL, now FIXED

Verified on this branch by reading `ControlCommandsRenderBounce.cpp:506-510`, `RenderQueue.h:117`,
`RenderQueue.cpp:336-338`, `BounceOutputs.cpp:138-144`, `BounceInPlace.h:100-119`, and reproduced by the
regression test below (RED: the staged file survives a refusal).

## The fix

Discard inside `add()`, while the by-value parameter still owns the job — the same model `BatchFreeze::start`
uses (`src/core/BatchFreeze.cpp:271`):

- `src/core/RenderQueue.cpp:336-343`: on `!hasCapacity()`, after incrementing `m_capacityRefusals`, a
  `Kind::Bounce` job's prepared render is discarded before `return -1`.
- `src/core/ControlCommandsRenderBounce.cpp:506-507`: the dead caller-side discard after `std::move(job)` is
  removed; the failure branch is now just `if (id < 0) { return capacityError(queue); }`.

Callers checked for consistency:

- `queue().add(job)` by-copy at `src/core/ControlCommandsRenderBounce.cpp:506` (move) and
  `src/core/ControlCommandsRenderQueue.cpp:124` (lvalue): both are `Kind::Render`/`Convert` there, so the new
  bounce-only discard does not touch them; the by-copy caller's `ownsSource` cleanup at
  `ControlCommandsRenderQueue.cpp:127` still sees a valid object on `id < 0`, unchanged.
- `queueRenderBounce` and `queueOutputTrackBounce` both funnel into `queueBounceImpl`, so one fix covers
  freeze_track / freeze_region / bounce_land / flatten / range_bounce and the output bounce.
- The early capacity check at `:488` still counts via `capacityRefusal()`; the `add()` path counts once via
  `++m_capacityRefusals` — exactly one increment per refusal, pinned by both tests.
- `discardPreparedRender` is safe here: it touches only the uninstalled staged+scratch state
  (`BounceOutputs.cpp:141` guard), never a committed output, and runs on the UI/control thread where
  `PreparedRender` is documented to live (`include/BounceInPlace.h:97`). Nothing new on the audio thread; no
  journal step is recorded on the refusal path, and the test pins the undo depth unchanged.
- `RenderJob`/`PreparedRender` are session-only ("jobs are not saved", `include/RenderQueue.h:105`), so no
  saved-project or registration/schema concerns.

## The regression test

`tests/src/core/RenderQueueFullRefusalTest.cpp` (new small binary, following the
`RenderQueueFreezeRefusalTest` precedent; `ControlRenderJobTest.cpp` is at Gate 7's 500-code-line limit, 497 on
the base, so the case could not go there — `tests/CMakeLists.txt:2013-2016` documents the same precedent).

`fullQueueAddDiscardsStagedBounceFile` fills the queue to `MaxJobs` with permanent jobs, then adds a
`Kind::Bounce` job whose `bounce.scratch` is a real `QTemporaryDir` and whose `bounce.stagedPath` points at a
pre-created `.part` file beside the destination (outside the scratch dir, so `~QTemporaryDir` cannot mask a
missing discard). It asserts `add()` returns -1, exactly one `capacityRefusals` increment, unchanged undo depth,
and that both the staged file and the scratch dir are gone. No sleeps, timers or races: the refusal is
synchronous.

An earlier version of this case inside `ControlRenderJobTest` also ran RED (exit 8) and GREEN (exit 0) before
being moved to its own binary for the file-length gate; the logs are build-1/2 and test-red-1/test-green-1/2.

## Commands and EXIT codes

Logs in `~/.config/kads/zene/state/runs/new-p21-56.r1/logs/`. `P` is the explicit list
`src/core/RenderQueue.cpp src/core/ControlCommandsRenderBounce.cpp`.

| Step | Command | EXIT |
|---|---|---|
| RED (case inside ControlRenderJobTest) | build-1.log `cmake --build build --target ControlRenderJobTest -j4` / test-red-1.log `ctest -R ControlRenderJobTest` | 0 / 8, `'!QFileInfo::exists(stagedPath)' returned FALSE` at `ControlRenderJobTest.cpp:585` |
| GREEN (same case, fix applied) | build-2.log / test-green-1.log | 0 / 0 |
| 4b revert proof (same case) | `git diff -- $P > logs/fix.patch && git apply -R logs/fix.patch` (build-3/test-red-2) / `git apply logs/fix.patch` (build-4/test-green-2) | 0 / 8, then 0 / 0 |
| gates on that shape | feature-check.log | 1: `FAIL file-length NEW: ... ControlRenderJobTest.cpp (526)` — test moved to its own binary |
| new binary GREEN | build-9.log `cmake --build build --target RenderQueueFullRefusalTest -j4` / test-green-3.log `ctest -R RenderQueueFullRefusalTest` | 0 / 0 |
| 4b revert, final shape | `git apply -R logs/fix.patch` (build-10.log) / test-red-3.log | 0 / 8, `'!QFileInfo::exists(stagedPath)' returned FALSE` at `RenderQueueFullRefusalTest.cpp:123` |
| 4b re-apply, final shape | `git apply logs/fix.patch` (build-11.log) / test-green-4.log `ctest -R "^(RenderQueueFullRefusalTest\|ControlRenderJobTest\|RenderJobQueueTest\|TaskCenterTest)$"` | 0 / 0 (4/4 passed) |
| neighbours | test-neighbours.log `ctest -R "^(RenderJobQueueTest\|TaskCenterTest)$"` | 0 (2/2 passed) |
| zene binary | build-11.log `cmake --build build --target RenderQueueFullRefusalTest ControlRenderJobTest zene -j4` | 0 |

## Self-check

- **Verdict backed by evidence:** REAL. `RenderQueue::add` takes `RenderJob` by value
  (`include/RenderQueue.h:117`); on refusal it returned -1 without storing the job
  (`src/core/RenderQueue.cpp:338`), destroying the parameter — and the real `PreparedRender` — before the
  caller resumed; the caller's `discardPreparedRender(&job.bounce)` at the old
  `ControlCommandsRenderBounce.cpp:509` therefore operated on a moved-from shell. The RED run proves the staged
  file survived (test-red-3.log, `RenderQueueFullRefusalTest.cpp:123`).
- **Fails without the fix, passes with it:** ctest EXIT=8 with the product diff reverted, EXIT=0 with it applied,
  proven twice (first inside `ControlRenderJobTest`: test-red-1/test-green-1 and test-red-2/test-green-2; then in
  the final binary: test-red-3/test-green-4), rebuilding the test target each time.
- **Deterministic:** the queue is filled synchronously to `MaxJobs` and `add()`'s refusal is synchronous; the
  staged file is pre-created by the test; no timer, sleep or thread is involved. The early-check path in
  `queueBounceImpl` is not used — the test drives `add()` directly, which is the seam the fix owns.
- **At the cause and complete:** the discard moved into `add()`, the only place that still owns the prepared
  render on the refusal path (mirrors `BatchFreeze::start`, `src/core/BatchFreeze.cpp:271`). Every caller of
  `add()` was checked (see "The fix"): the by-copy `queued()` path keeps its `ownsSource` cleanup; the move
  caller no longer discards a moved-from object; `cancelQueued` (`src/core/RenderQueue.cpp:533`) already
  discards on the in-queue lvalue and is unaffected.
- **No collateral damage:** refusal still returns -1 and counts exactly one `capacityRefusals` increment
  (pinned by the new test and by the existing `ControlRenderJobTest` capacity assertions, test-green-4.log
  4/4). Saved data is untouched (jobs are session-only). No control command was added (the
  ControlCommandsSnapshot canary is untouched). Nothing new allocates, locks or logs on any realtime or worker
  thread; the discard runs on the UI/control thread like every other `discardPreparedRender` call.
- **Undo:** the refusal path records no journal step; the new test asserts the undo depth is unchanged.
- **Registration:** `tests/src/core/RenderQueueFullRefusalTest.cpp` is listed in `tests/CMakeLists.txt`
  (`LMMS_TESTS`), `tests/fork-sources.txt` and `tests/all-sources.txt`, with this report in `fork-sources.txt`;
  both list files end with a newline. `src/core/RenderQueue.cpp` and
  `src/core/ControlCommandsRenderBounce.cpp` are inherited files changed only for this bug; they are already
  registered, and `no-upstream-regression` passes.

## Other findings

None.
