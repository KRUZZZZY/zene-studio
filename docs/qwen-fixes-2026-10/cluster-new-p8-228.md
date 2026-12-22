FIXED

# Cluster new-p8-228 — Repeat retriggers fell behind after a clock jump

Finding (Luna patrol, "BUG 6", historical line `src/core/SessionScheduler.cpp:219`): a held Repeat slot advances
`startedTick` by only one grid step per `advanceLaunchState()` call. When the transport jumps across several grid
lines, the clip emits stale retriggers one per audio period and its phase stays behind the clock.

## Verdict and evidence

**REAL.** The retrigger helper before this change (`src/core/SessionScheduler.cpp:171-197`, quoted from the removed
hunk in `logs/fix.patch`) did exactly one step per call:

```cpp
const std::int64_t next = static_cast<std::int64_t>( state.startedTick )
	+ static_cast<std::int64_t>( state.retriggerTicks );
...
if( positionTicks < static_cast<tick_t>( next ) ) { return false; }
state.startedTick = static_cast<tick_t>( next );
```

A forward seek is one period with a much larger `positionTicks`, and nothing resets the slot:

- the seek command is `ControlCommandsTransport.cpp:49-58` (`setTransportPosition` -> `Song::setPlayPos`), and
  `Song::setPlayPos` only writes the timeline ticks (`include/Song.h:372-379`); it does not touch the scheduler;
- the session clock follows the transport when it runs: `src/core/SessionScheduler.cpp:431-435`
  (`m_positionTicks = snapshot.positionTicks`), so the next period sees the jumped position;
- no seek path resets the scheduler: its two production callers are a project clear
  (`src/core/Song.cpp:1876`, `m_sessionScheduler.reset()`) and a transition batch too large for the command
  queue (`src/core/SessionTransitions.cpp:98-103`), neither of them the transport.

The product contract is "while held it **starts over at every grid line**" (`docs/SESSION-SCHEDULER.md:120`). With a
position of 1000 and a bar grid of 192, the old helper set `startedTick = 192` — a line four bars in the past — and
repeated that for 384, 576, 768, 960 over the following periods: four `Retriggered` events for bars the clip never
played. `afterLaunchEvents` publishes each of those lines (`publishStart`, `src/core/SessionFollow.cpp:220`) and
records an arrangement start/stop pair on it (`:229-230`), and the render position is derived from that origin:
`tick_t position = m_positionTicks - origin` (`src/core/SessionPlayback.cpp:186-193`), so during the catch-up periods
the clip rendered 1000-192 = 808 ticks in, then 424, then 40 — walking backwards through positions it never reached.

The RED run is that machine answer: `test-1-red.log` — `FAIL! : repeatCatchesUpWithAClockThatJumpedSeveralLines()
Actual (slot.state.startedTick): 192 / Expected (tick_t( 960 )): 960`, ctest `EXIT=8`.

## The fix

One helper, one call site, no header change (`src/core/SessionScheduler.cpp`):

```cpp
bool retriggerOnLatestDueGridLine( SlotLaunchState& state, tick_t positionTicks ) noexcept
{
	const std::int64_t step = static_cast<std::int64_t>( state.retriggerTicks );
	if( step <= 0 ) { return false; }
	const std::int64_t start = static_cast<std::int64_t>( state.startedTick );
	const std::int64_t lines
		= ( static_cast<std::int64_t>( positionTicks ) - start ) / step;
	if( lines <= 0 ) { return false; }
	state.startedTick = static_cast<tick_t>( start + lines * step );
	++state.startCount;
	return true;
}
```

- `lines` is the whole number of grid lines between the line the clip is on and the clock; the divider truncates
  toward zero, so a clock behind `startedTick` yields `lines <= 0` and no retrigger (behaviour unchanged).
- The new line is the **last** one at or before the clock, so one period that sees a jump lands the clip on the line
  the transport is actually on and emits **one** `Retriggered`; the periods after it emit none until the next line.
- It is still one start: `startCount` moves by one per event, and `afterLaunchEvents` records one stop/start pair at
  the line that start belongs to.
- Range: the line taken is `<= positionTicks` and both are `tick_t` (`include/LmmsTypes.h:35`), so the arithmetic
  cannot leave the type — the 33-bit sum and its range guard are gone rather than relocated. The existing
  range-end test (`repeatRetriggerStopsAtTheEndOfTheTickRange`) is unchanged and still passes.
- The helper is renamed from `retriggerOnNextGridLine` because "next line" is no longer what it computes; it is in the
  file's anonymous namespace with a single call (`src/core/SessionScheduler.cpp:258`).

## Test matrix

| path | what proves it | result |
| --- | --- | --- |
| normal | held Repeat still retriggers on every bar line when the clock advances a period at a time | `repeatRetriggersOnEveryBoundaryWhileHeld` PASS in `test-1-red.log` and `test-2-green.log` |
| failure (the bug) | one period sees the transport at tick 1000 after the clip started at 0: exactly one `Retriggered`, `startedTick == 960`, `startCount == 2` | `repeatCatchesUpWithAClockThatJumpedSeveralLines` — FAIL EXIT 8 before, PASS after |
| exhaustion / catch-up | the rest of that bar (1004..1148, one period each) emits no further retrigger and does not move `startedTick`; a jump that lands on a line (1152) retriggers once, on it | same test, second and third block |
| reconfiguration | `None` quantisation (`retriggerTicks == 0`) still never retriggers; the helper's `step <= 0` guard is explicit | `repeatWithoutAGridDoesNotRetrigger` PASS both runs |
| range end | a line past `INT32_MAX` still never fires; the last line that fits still fires | `repeatRetriggerStopsAtTheEndOfTheTickRange` PASS both runs |
| audio-thread constraints | the changed code is integer arithmetic; the engine's allocation probes still measure zero allocations on `processAudio` | `audioThreadPathDoesNotAllocate`, `controlThreadPathDoesNotAllocate` PASS both runs |
| platform build | no header, no Qt API, no new include; `std::int64_t` only | `build-1-red.log`, `build-2-green.log` EXIT 0 |

The regression test is deterministic: it drives the pure `advanceLaunchState()` with an injected
`SessionClockContext` (`clock( tick )`) and slot fields — no wall clock, no sleeps, no threads, no engine. It lives in
the area's existing test file, `tests/src/core/SessionSchedulerTest.cpp:345`.

## Callers and siblings checked

- `retriggerOnLatestDueGridLine` has one caller, the retrigger block of `advanceLaunchState()`
  (`src/core/SessionScheduler.cpp:252-262`), and that is the only place a retrigger event is produced; the engine
  reaches it from `SessionScheduler::advanceSlots` (`:453-470`), once per active slot per period.
- Other producers of `startedTick` are untouched and stay consistent: the launch line
  (`src/core/SessionScheduler.cpp:234-240`), the Follow Action outcomes (`src/core/SessionFollow.cpp:339,357`) and the
  scene-follow jump (`src/core/SessionSceneFollow.cpp:298`).
- Consumers only read the value: `afterLaunchEvents` (`src/core/SessionFollow.cpp:211-251` — counters, published
  start line, phase origin, recorder ring), the render position (`src/core/SessionPlayback.cpp:168,186-193`) and the
  audio recorder's slot start (`src/core/SessionAudioRecorder.cpp:136`). The fix moves the value onto a line that is
  actually due, so every one of them now gets a real line.
- Siblings deliberately unchanged, listed under Other findings: the `LaunchPending` branch (`:234-240`) still starts
  a launch at the line it was scheduled for even if a seek jumped past it, and `evaluateFollow`'s
  `followNextTick += step` (`src/core/SessionFollow.cpp:307`, due test at `:254-265`) advances one action time per period, the same
  one-step shape in a different feature. Both are separate behaviour decisions and neither is this finding.

## No collateral damage

- No data format, schema or save path touched. Launch state is not persisted ("launch state is by contract not saved",
  `tests/control-session-transitions.py:18-19`), so old projects load and render exactly as before.
- No new limit or check that could reject another caller: the only guard is `step <= 0`, which the caller already
  implies (`state.retriggerTicks > 0`), and the line taken is bounded by the clock rather than by a limit.
- No new control command, no transaction, no undo step: `ControlCommandsSnapshot` is untouched.
- The rest of `SessionSchedulerTest` passes in both runs: `test-1-red.log` reports `Totals: 25 passed, 1 failed`, the
  one failure being the new test, and `test-2-green.log` reports `1/1 tests passed` with EXIT 0.

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-228.r1/logs/`. Worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-228`, branch
`bugs/qwen-new-p8-228`, base `8e48d6bd3`. Every build ran with `-j4` from `build/`, every ctest from `build/tests`.

| # | command | exit |
| --- | --- | --- |
| 1 | `cmake --build . --target SessionSchedulerTest -j4 > …/logs/build-1-red.log 2>&1` | 0 |
| 2 | `ctest -R SessionSchedulerTest --output-on-failure > …/logs/test-1-red.log 2>&1` | **8** — `repeatCatchesUpWithAClockThatJumpedSeveralLines`: actual `startedTick` 192, expected 960; 25 passed, 1 failed |
| 3 | `cmake --build . --target zene SessionSchedulerTest -j4 > …/logs/build-2-green.log 2>&1` | 0 |
| 4 | `ctest -R SessionSchedulerTest --output-on-failure > …/logs/test-2-green.log 2>&1` | 0 (1/1) |
| 5 | `git diff -- src/core/SessionScheduler.cpp > …/logs/fix.patch` | 0 (68 lines: the whole product change) |
| 6 | `git apply -R …/logs/fix.patch > …/logs/apply-reverse.log 2>&1` | 0 (`APPLY_REVERSE_EXIT=0`) |
| 7 | `cmake --build . --target zene SessionSchedulerTest -j4 > …/logs/build-3-reverted.log 2>&1` | 0 |
| 8 | `ctest -R SessionSchedulerTest --output-on-failure > …/logs/test-3-red-after-revert.log 2>&1` | **8** — the new test alone: actual 192, expected 960 |
| 9 | `git apply …/logs/fix.patch > …/logs/apply-forward.log 2>&1` | 0 (`APPLY_FORWARD_EXIT=0`) |
| 10 | `cmake --build . --target zene SessionSchedulerTest -j4 > …/logs/build-4-reapplied.log 2>&1` | 0 |
| 11 | `ctest -R SessionSchedulerTest --output-on-failure > …/logs/test-4-green-after-reapply.log 2>&1` | 0 (1/1) |
| 12 | `ctest -R "Session" --output-on-failure > …/logs/test-5-session-family.log 2>&1` | **8** — see the note below |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/logs/feature-check-1.log 2>&1` | 0 — `RESULT: PASS` on all eight gates |

Note on row 12: of the 39 tests matching `Session`, 5 passed (including `SessionSchedulerTest`), 2 were Skipped,
31 were **Not Run** because their executables do not exist in this build tree (e.g. `SessionPlaybackTest`,
`SessionFollowTest`, `SessionSchedulerRenderTest` — `ls` reports "No such file or directory"; they were never built
here, so they are not claimed as passing), and `ControlSessionTransitions` failed. That failure is pre-existing and
unrelated to this change:

- the test never selects a launch mode (no `mode` key in `tests/control-session-transitions.py`), so the slot keeps
  its default, `LaunchMode::Trigger` (`include/SessionModel.h:202`); the retrigger branch this fix changes requires
  `mode == LaunchMode::Repeat` (`src/core/SessionScheduler.cpp:252`), so the changed code is never reached;
- the test performs no seek: it launches with `session.launch_slot` (`tests/control-session-transitions.py:146`), and
  its transport is left running;
- the two failing checks are audible-output checks fed by a live meter that reports `None` for the whole MIDI section
  (`live midi-idle None LUFS`, `live midi-launched None LUFS`) and a render measured at `-400.0 dBFS`; the audio
  cells in the same run measure `-6.7 LUFS`, so the meter itself works;
- the same test failed on base product code in this tree (`docs/qwen-fixes-2026-10/cluster-new-p14-294.md:68`,
  "pre-existing") and in `docs/qwen-fixes-2026-10/cluster-new-p10-62.md:66-69`.

I did not re-run `ControlSessionTransitions` with the fix reverted: the two arguments above are code-level (the
branch is unreachable), and the prior base-code run is the control.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted with
  `git apply -R …/logs/fix.patch` (`APPLY_REVERSE_EXIT=0`, `apply-reverse.log`), rebuilt (`build-3-reverted.log`,
  EXIT 0), ran `ctest -R SessionSchedulerTest`: EXIT **8**, only
  `repeatCatchesUpWithAClockThatJumpedSeveralLines` failing with actual 192 vs expected 960
  (`test-3-red-after-revert.log`). Restored with `git apply …/logs/fix.patch` (`APPLY_FORWARD_EXIT=0`,
  `apply-forward.log`), rebuilt (`build-4-reapplied.log`, EXIT 0), ran it again: EXIT **0**
  (`test-4-green-after-reapply.log`). The first RED run, before any fix existed, was `test-1-red.log` EXIT 8.
- **The test is deterministic.** It injects the clock (`SessionClockContext` from `clock( tick )`) and the slot's own
  fields (`startedTick`, `retriggerTicks`, `held`, `phase`) into the pure `advanceLaunchState()`; no wall clock, no
  sleeps, no threads, no engine object, no I/O. The catch-up is measured as an event count over a fixed list of
  injected positions.
- **The fix is at the cause and complete.** The one-step advance was the only producer of a retrigger line; it is now
  one named helper that computes the last due line, with one call site (`src/core/SessionScheduler.cpp:258`). Callers
  and siblings are listed above; the two same-shape siblings (`LaunchPending`, Follow Action due time) are separate
  features and are recorded under Other findings rather than changed here.
- **No collateral damage.** Nothing persisted changes (launch state is not saved), no command or undo path touched,
  no new limit added, and every other `SessionSchedulerTest` slot - including
  `repeatRetriggerStopsAtTheEndOfTheTickRange` - passes before and after (`test-1-red.log`, `test-2-green.log`).
  `old projects` are untouched: no loader, schema or attribute is in the diff. The wider `-R "Session"` run's only
  failure, `ControlSessionTransitions`, cannot reach the changed branch (Trigger mode, no seek — see the note under
  the command table) and fails identically on base product code.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, and the pre-fix expression
  (hunk in `logs/fix.patch`) plus the RED exit 8 are the evidence that it was real.
- **Realtime.** `advanceLaunchState()` runs on the audio thread via `SessionScheduler::advanceSlots`
  (`src/core/SessionScheduler.cpp:453-470`, called from `processAudio` `:486`). The change is integer division,
  multiplication and one store: no allocation, free, lock, wait, log, signal, Qt call or I/O. The existing allocation
  probes (`audioThreadPathDoesNotAllocate`, `controlThreadPathDoesNotAllocate`) still measure 0 in
  `test-2-green.log`. No new shared state, so no new race; local TSan does not run on this box, as the brief says.
- **Undo.** No command, transaction or undo code touched; launch state is not part of the undo stack, so undo depth
  and `undone_commands` are unchanged. One honest step is irrelevant here because the fix adds no step.
- **Gates.** `feature_check.py` prints `RESULT: PASS` with EXIT 0 on all eight rows (`feature-check-1.log`), including
  `fork-sources` (the file was already registered: `tests/fork-sources.txt:2307`,
  `tests/src/core/SessionSchedulerTest.cpp:3111`) and both ratchets ("no new item in your files").
- **Portability (Qt 5.15 / MSVC / macOS).** No Qt API, no header, no new include, no `std::filesystem`, no
  `windows.h` names; only `std::int64_t` arithmetic already used by the file.

## Other findings

Not fixed here (outside this finding's scope):

1. `src/core/SessionScheduler.cpp:234-240` — a `LaunchPending` slot fires at the line it was scheduled for even if a
   seek jumped past it, so the same seek publishes a start on a line already in the past (once, not per period). It
   changes what `pendingTick` means for every launch, so it needs its own decision.
2. `src/core/SessionFollow.cpp:307` (`followActionDue`, `:254-265`) — `slot.followNextTick += step` advances one action time per period, so a
   clock jump fires the Follow chain once per period on past action times (a scene jump per action). The same shape
   as this bug, in the Follow Action feature.
3. `ControlSessionTransitions` (row 12 above) fails in this tree for live-metered MIDI audio; pre-existing, evidenced
   in `cluster-new-p14-294.md:68` and `cluster-new-p10-62.md:66-69`.
