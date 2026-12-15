FIXED

# Cluster 4928: launch and stop commands ignore scheduler enqueue failures

Verdict: REAL for `session.stop_slot` (measured RED below) and for the launch presses as a
latent lie (unreachable today only because 4927's pre-check runs first); FALSE-POSITIVE for
`session.stop_all`, which queues nothing and cannot be dropped. The fix checks every enqueue
in `ControlCommandsSessionLaunch.cpp` and refuses instead of reporting success.

## Evidence

Scheduler contract: every request returns whether the bounded queue (256 entries,
`include/SessionScheduler.h:225`) accepted it - `requestLaunch`/`requestStop`/
`requestSceneLaunch` are `bool ... noexcept` (SessionScheduler.h:235,242,368) and a refused
push increments `droppedCommands()` (`src/core/SessionScheduler.cpp:265-275`). `reset()` is
different: one atomic generation increment, never queued (SessionScheduler.h:246-249,
SessionScheduler.cpp:299-302).

- `session.stop_slot` (REAL, measured): the pre-fix handler at
  `src/core/ControlCommandsSessionLaunch.cpp:285` (historical numbering) called
  `requestStop(...)` ignoring the result and always replied `stop_requested: true`. With the
  queue full the stop was dropped, the clip kept playing, and the reply claimed success.
  RED: `aStopSlotIsRefusedWhenTheQueueCannotTakeIt` failed with `'!refused.ok' returned
  FALSE. (a stop that could not queue reported success)` (test-red-1.log, EXIT=8).
- Launch presses (REAL as written, unreachable today): `launchOne` ignored `requestLaunch`'s
  result and `launchCells` appended every cell to `launched` regardless; `launchRow` ignored
  `requestSceneLaunch` (the scene marker). Today 4927's `launchFitsQueue` pre-checks
  content + presses (+ marker) against `commandQueueSpace()` before anything is queued
  (`ControlCommandsSessionLaunch.cpp:174` launch_slot, `:251` launch_scene incl. the marker,
  `ControlCommandsSessionSubScenes.cpp:165` sub-scene), the model thread is the queue's only
  producer (the premise 4927 documents, e.g. `ControlCommandsSessionAudioRecord.cpp:222-224`
  and `src/core/SessionTransitions.cpp:92-93`), and the content count is exact (one push per
  non-empty cell: `src/core/SessionPlayback.cpp:228-269`). So a press failure cannot be
  reached through the public commands on this branch - which is why no new launch test can go
  RED - but the handlers still claimed success for any press the queue did drop.
- `session.stop_all` (FALSE-POSITIVE part): it calls only `reset()` (now
  `ControlCommandsSessionLaunch.cpp:340`), an atomic increment that never enters the queue,
  so a full queue cannot refuse it. The control test `aStopAllSucceedsWhenTheQueueIsFull`
  passes with a full queue both before and after this fix (it PASSED in the RED run,
  test-red-1.log). Left unchanged.

## Fix (model thread only; no audio-thread, schema, undo or command changes)

- `launchOne` returns the enqueue result (`ControlCommandsSessionLaunch.cpp:83-92`);
  `session.launch_slot` refuses `Busy` when its press is dropped (`:182`).
- `launchCells` stops at the first dropped press and reports it via the new `allQueued`
  out-param (`:367`, declared `src/core/ControlCommandsSessionShared.h:483`);
  `session.launch_scene` refuses `Busy` naming how many of the expected clips queued
  (`:260`), and `session.subscene_launch` does the same
  (`src/core/ControlCommandsSessionSubScenes.cpp:169-175`).
- `launchRow` checks the scene-marker enqueue (now `:206`) and folds it into `allQueued`;
  the marker is not attempted after a dropped press.
- `session.stop_slot` refuses `Busy` when `requestStop` is dropped (now `:310`), with the
  same "the stop queue is full" wording `session.record_slot`'s cancelled-stop refusal
  already uses (`src/core/ControlCommandsSessionAudioRecord.cpp:158`). Success replies,
  result schemas and the `launchFitsQueue` pre-check are unchanged, so a launch that fitted
  before still fits and replies identically.

Siblings checked, already correct and untouched: `session.release_slot`/`jump_slot`
(`ControlCommandsSessionPerform.cpp:83-100`), `session.follow_set`/`scene_follow_set`
(`ControlCommandsSessionFollow.cpp:431-437`, `ControlCommandsSessionSceneFollow.cpp:114-118`)
all refuse on a dropped enqueue; `session.record_slot` checks its press
(`ControlCommandsSessionAudioRecord.cpp:231-235`); `session.launch_group` inherits the fix
through `session.launch_slot` and already reports per-cell refusals
(`ControlCommandsSessionPerform.cpp:210-213`); `syncSessionLauncher` pre-counts publishes
*and* stops, resetting the launcher when they cannot fit (`SessionTransitions.cpp:94-109`).

## Regression tests

`tests/src/core/SessionPlaybackRenderTest.cpp` (deterministic: the queue is filled with
`requestJump` until `commandQueueSpace()==0`, drained by calling `processAudio` with a fixed
clock; no sleeps, threads or wall-clock):

- `aStopSlotIsRefusedWhenTheQueueCannotTakeIt` (:327) - full queue: stop_slot must fail
  `Busy`, queue still empty, the refused push counted in `droppedCommands()`; after one
  drained period the same stop is accepted. FAILS pre-fix, PASSES post-fix.
- `aStopAllSucceedsWhenTheQueueIsFull` (:351) - control for the false-positive part:
  stop_all still succeeds on a full queue.
- `buildOneCellGrid` helper (:410).

Matrix: normal path (accepted stop after drain, in the same test; all pre-existing launch
tests still pass), failure (stop on a full queue), exhaustion (queue filled to exactly 0
free entries), reconfiguration (drain, then the same command succeeds), audio thread (no
scheduler/audio code changed - the new branches are bool checks on the model thread),
platform (built and run on this Qt 6.12 box; no Qt-6-only API added).

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4928.r1/logs)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target SessionPlaybackRenderTest -j4` | 0 | build-1.log |
| RED | `ctest -R '^SessionPlaybackRenderTest$' --output-on-failure` (build/tests) | 8 (`aStopSlot...: '!refused.ok' returned FALSE`, others pass incl. stop_all control) | test-red-1.log |
| GREEN build | `cmake --build build --target zene SessionPlaybackRenderTest SessionPlaybackTest SessionAudioRecordTest SessionSubSceneTest -j4` | 0 | build-2.log |
| GREEN | `ctest -R '^(SessionPlaybackRenderTest\|SessionPlaybackTest\|SessionAudioRecordTest\|SessionSubSceneTest)$'` | 0 (4/4) | test-green-1.log |
| 4b revert | `git diff -- <3 product files> > fix.patch && git apply -R fix.patch` | 0 | fix.patch |
| 4b rebuild | `cmake --build build --target SessionPlaybackRenderTest -j4` | 0 | build-red-2.log |
| 4b reverted tests | `ctest -R '^SessionPlaybackRenderTest$'` | 8 (new stop test FAILS) | test-red-2.log |
| 4b reapply | `git apply fix.patch` | 0 | |
| 4b rebuild | `cmake --build build --target zene SessionPlaybackRenderTest -j4` | 0 | build-green-2.log |
| 4b reapplied tests | `ctest -R '^SessionPlaybackRenderTest$'` | 0 | test-green-2.log |
| Family build | 9 sibling Session/Record test targets + zene already built, `-j4` | 0 | build-3.log |
| Family | `ctest -R '^(SessionSchedulerTest\|...\|SessionArrangementRecordTest)$'` | 0 (9/9) | test-family-1.log |
| Control socket | `ctest -R '^ControlSessionLaunch$' --output-on-failure` | 0 | test-controlsessionlaunch-1.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, RESULT: PASS (all 8 gates) | gates-1.log |
| Gates (final, with this report) | same command | 0, RESULT: PASS (5 changed files) | gates-2.log |

## Self-check

- Reverted/applied: with the three product files reverted (`git apply -R
  fix.patch`, EXIT=0), rebuild EXIT=0, `ctest -R '^SessionPlaybackRenderTest$'` EXIT=8 with
  `aStopSlotIsRefusedWhenTheQueueCannotTakeIt` FAIL (`'!refused.ok' returned FALSE`,
  test-red-2.log; the first RED run before any fix failed identically, test-red-1.log EXIT=8).
  With the fix reapplied (`git apply fix.patch`, EXIT=0), rebuild EXIT=0, same ctest EXIT=0
  (test-green-2.log). The launch-press checks share the same revert: they are unreachable
  through the public commands today (4927 pre-check, see Evidence), so the stop test is the
  one that goes RED; the launch branches are the same checked-return pattern applied to
  `requestLaunch`/`requestSceneLaunch`.
- Deterministic: no sleeps, timers, threads or wall-clock. Seam: the test fills the bounded
  queue directly with `requestJump` until `commandQueueSpace()==0` (no audio thread drains
  it in this binary) and drains it by calling `SessionScheduler::processAudio` with a fixed
  injected `SessionClockContext` (`testClock()`, ticksPerBar 192) - the same seam the 4927
  tests in this file use. Queue-full state is reached by counting, not by racing.
- Complete: every enqueue in the changed file is now checked - `requestLaunch` via
  `launchOne` (`:92`, callers `:182` and `launchCells`), the scene marker (`:206`), and
  `requestStop` (`:310`). Both `launchCells` callers were updated and refuse on a partial
  queue (`:260` scene, `ControlCommandsSessionSubScenes.cpp:172` sub-scene);
  `session.launch_group` inherits the refusal through `session.launch_slot`. Siblings outside
  the file were checked and already refuse or pre-count (release/jump, follow sets,
  record_slot, syncSessionLauncher - see Fix). `session.stop_all` needed no change (below).
- No collateral damage: no model, save/load or schema code changed, so old projects load
  exactly as before; success replies are byte-identical (same fields, same values - the
  checks only turn a previously-claimed success into `Busy` when the enqueue itself failed).
  No new limit: the only refusals happen when the scheduler itself dropped the press, a case
  that previously reported a launch/stop that never happened. `launchFitsQueue`'s 4927
  pre-check is untouched, so launches that fitted still fit. No audio-thread code changed
  (model-thread bool checks only: no allocation, lock, wait or log added there), no undo
  entry and no new control command. Gates PASS (gates-2.log). The Session family passed
  (9/9, test-family-1.log) plus `SessionPlaybackTest`/`SessionAudioRecordTest`/
  `SessionSubSceneTest` (test-green-1.log) and `ControlSessionLaunch` (socket transcript).
- FALSE-POSITIVE part (`session.stop_all` only): `SessionScheduler::reset()` is one atomic
  generation increment that never enters the bounded queue
  (`include/SessionScheduler.h:246-249`, `src/core/SessionScheduler.cpp:299-302`), so it
  cannot be dropped and `reset_requested: true` is always honest. Evidence:
  `aStopAllSucceedsWhenTheQueueIsFull` passes on a completely full queue (and passed
  pre-fix in test-red-1.log). The overall verdict is FIXED because `stop_slot` and the
  launch presses were real.

## Other findings

- `src/core/LaunchBindings.cpp:180` (`release()` on the MIDI-controller path, UI thread)
  ignores `requestRelease`'s result. It has no reply channel to lie on (fire-and-forget
  controller input, like a dropped MIDI note), so it is outside this finding; noted, not
  changed.
- `publishContentBeforeLaunch` still ignores `publishSessionSlotContent`'s count. It is
  covered by 4927's exact pre-count (one push per non-empty cell, checked before any push),
  the same reasoning cluster 4927 recorded for `ControlCommandsSessionAudioRecord.cpp`;
  checking the published count against `sessionContentCommandCount` would be cheap
  defence-in-depth if a future producer/thread ever breaks the sole-producer premise.
  Proposed as a follow-up, not expanded here.
- Local TSan does not run on this box (per AGENTS.md); the race argument is by inspection:
  only the model thread pushes, the audio thread only pops, so between the pre-check and the
  pushes the space can only grow, and any push that still fails now refuses honestly.
