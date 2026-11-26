FIXED

# Cluster new-p16-220 — Repeat retrigger tick can overflow

Finding (Luna patrol, "BUG 2", historical line `src/core/SessionScheduler.cpp:219`): `startedTick + retriggerTicks`
can overflow signed `tick_t`; a Repeat slot still held near the maximum tick reaches another grid line and the next
tick becomes invalid.

## Verdict and evidence

**REAL.** The line was

```cpp
const tick_t next = state.startedTick + state.retriggerTicks;   // :219 before the fix
if( ctx.positionTicks >= next ) { ... }
```

`tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), and both operands are `tick_t`
(`include/SessionScheduler.h:171` `startedTick`, `:174` `retriggerTicks`), so the sum needs 33 bits near the end of
the range. Signed overflow is undefined; the built binary wraps it. With `startedTick = INT32_MAX - 100` and a one-bar
grid (192 ticks) the line is `2147483739`, which wraps to `-2147483557`. The very next statement compared
`ctx.positionTicks >= next`, and a *negative* line is always "already reached", so:

- `startedTick` was set to the negative line and a `Retriggered` event was emitted;
- every following audio period retriggered again (the sum of a negative `startedTick` and a small step stays below the
  clock for a long time), i.e. a retrigger per period instead of one per grid line;
- the negative start line is handed on to `afterLaunchEvents` (`src/core/SessionFollow.cpp:226-227`) and becomes the
  render origin in `tick_t position = m_positionTicks - origin` (`src/core/SessionPlayback.cpp:188`), which overflows
  in the same direction.

The RED run shows the machine answer `2` (`LaunchEvent::Retriggered`) where the contract says `0`
(`LaunchEvent::None`) — `tests/src/core/SessionSchedulerTest.cpp(360)`, logs `test-1-red.log`, `test-9-red-final.log`.

Range-end reachability. `startedTick` is either the launch grid line from `launchTickAt()` or the previous retrigger
line, and both are bounded by the session clock's `positionTicks`, itself a `tick_t`:

- with the transport running the session clock *is* the song position (`src/core/SessionScheduler.cpp:425-430`), and a
  project can hold positions near the limit — the same long-position premise the train accepted for
  `docs/qwen-fixes-2026-10/cluster-new-p16-282.md` (clip starts are accepted as any nonnegative `int`, and the ruler's
  "set loop end here" action can leave a negative begin, `src/gui/editors/TimeLineWidget.cpp:610-615`);
- with the transport stopped the clock free-runs and accumulates `m_freeRunFrames` with no ceiling
  (`src/core/SessionScheduler.cpp:441-443`); at 44.1 kHz, 120 BPM, 4/4 that is roughly 65 days of uninterrupted
  free-run, so this is a range-end defect rather than an everyday one.

It is still a real defect: `advanceLaunchState()` is `LMMS_EXPORT`ed, documented as pure and driven directly by the
tests with arbitrary `tick_t`, and a pure state machine that answers "retriggered" for a line it cannot represent is
wrong however long the input takes to reach. `cluster-new-p16-282` was fixed on the same reasoning for a `tick_t`
distance.

## The fix

New helper `retriggerOnNextGridLine()` at `src/core/SessionScheduler.cpp:171-196` (inside the file's existing
anonymous namespace, beside `pressSlot`/`releaseSlot`/`stopSlot`), and the retrigger block of `advanceLaunchState()`
now calls it (`src/core/SessionScheduler.cpp:247-256`):

```cpp
bool retriggerOnNextGridLine( SlotLaunchState& state, tick_t positionTicks ) noexcept
{
	const std::int64_t next = static_cast<std::int64_t>( state.startedTick )
		+ static_cast<std::int64_t>( state.retriggerTicks );
	if( next > std::numeric_limits<tick_t>::max() )
	{
		return false;
	}
	if( positionTicks < static_cast<tick_t>( next ) )
	{
		return false;
	}
	state.startedTick = static_cast<tick_t>( next );
	++state.startCount;
	return true;
}
```

- Behaviour at the limit is defined: a line past the last representable tick cannot be reached (the clock it is
  compared against is a `tick_t` too), so nothing follows the last line that fits — the slot keeps playing where it is
  instead of wrapping to a negative line.
- For every input whose sum fits, the helper's `next` equals the old value, so nothing else changes.
- `#include <cstdint>` and `#include <limits>` added at `src/core/SessionScheduler.cpp:27-28` (own header first, then
  system headers — the file's existing style). No header change, no declaration moved.
- The code stays pure integer arithmetic: no allocation, no lock, no log, no I/O on the audio thread.

Why a helper rather than an inline guard: the first version put the guard inline and the complexity gate then reported
`new function over target: lmms::advanceLaunchState@198-245@src/core/SessionScheduler.cpp (CCN 11)`
(`logs/submit-check-1.log`, limit 10). Moving the check and the limit decision into their own function restores the
caller's count and keeps the guard in one named place; `feature-check-3.log` is PASS on every gate.

## Test matrix

| path | what proves it | test | result |
| --- | --- | --- | --- |
| normal | Repeat still restarts on every bar line while held (unchanged path) | `repeatRetriggersOnEveryBoundaryWhileHeld` | PASS in `test-1-red.log` (before the fix) and `test-10-green-final.log` |
| failure (the bug) | held slot whose next line is 92 ticks past the end: no retrigger, `startedTick` unchanged, `startCount` unchanged | `repeatRetriggerStopsAtTheEndOfTheTickRange` | FAIL exit 8 before the fix, PASS exit 0 after |
| boundary / exhaustion | the LAST line that fits (`startedTick = max - 192`, next line exactly `INT32_MAX`) still retriggers; at `INT32_MAX` nothing follows, so no per-period loop | `repeatRetriggerStopsAtTheEndOfTheTickRange` (second half) | FAIL before the fix, PASS after |
| reconfiguration | a Repeat slot launched with `None` quantisation (no grid, `retriggerTicks == 0`) still never retriggers | `repeatWithoutAGridDoesNotRetrigger` | PASS both runs |
| audio-thread constraints | the changed code is pure integer math; the engine's allocation probe still measures zero allocations on `processAudio` | `audioThreadPathDoesNotAllocate`, `controlThreadPathDoesNotAllocate` | PASS both runs |
| platform build | `std::int64_t` / `std::numeric_limits` only, no Qt API added, no header change; builds as part of `zene` and the tests | `build-1-red.log`, `build-8-green-final.log` | EXIT 0 |

The regression test is deterministic: it injects the clock (`clock( kMaxTick )`) and the slot's fields (`startedTick`,
`retriggerTicks`, `held`, `phase`) into the pure `advanceLaunchState()` — no wall clock, no sleeps, no threads.

## Callers and siblings checked

- `startedTick` producers: the launch line in `advanceLaunchState()` and the retrigger line itself. The overflowing sum
  existed once in the tree (`src/core/SessionScheduler.cpp:219` before the fix) and now lives once, in the helper.
- `startedTick` consumers: `src/core/SessionFollow.cpp:180,189,206-207,226-227` (counters, phase origin, recorder ring),
  `src/core/SessionPlayback.cpp:168,187-188` (render position), `src/core/SessionAudioRecorder.cpp:135`. They only read
  the value; the fix can only remove a negative value from this path, so their arithmetic is unchanged for in-range
  input.
- The other comparison in the same function (`positionTicks >= state.pendingTick`) is a comparison, not a tick
  construction, and is unchanged.
- Same latent class, deliberately NOT changed here (other features, listed under Other findings): `launchTickAt`
  rounding (`src/core/SessionScheduler.cpp:68`), Follow Action ticks (`include/SessionFollow.h:300`,
  `src/core/SessionFollow.cpp:237,261`), and the free-run `double`→`tick_t` conversion
  (`src/core/SessionScheduler.cpp:441-443`).

## No collateral damage

- No data format, no serialization, no schema: the launch state is not persisted (it "lives on the SessionScheduler and
  is deliberately not serialized", `src/core/ControlReversibilityTableSessionView.cpp:100`), so old projects load and
  render exactly as before.
- No new limit that other callers could trip: the guard fires only when the retrigger line is not representable, and no
  legitimate grid line is outside `tick_t`.
- The whole existing `SessionSchedulerTest` suite (24 slots), `SessionSchedulerRenderTest` (a real headless render) and
  `SessionPlaybackTest` are green before and after the change.

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-220.r1/logs/`. Builds ran with `-j4`; worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-220`, pre-fix base commit
`3436a808b6`.

| # | command | exit |
| --- | --- | --- |
| 1 | `cmake --build build --target SessionSchedulerTest -j4 > …/logs/build-1-red.log 2>&1` | 0 |
| 2 | `cd build/tests && ctest -R '^SessionSchedulerTest$' --output-on-failure > …/logs/test-1-red.log 2>&1` | **8** (first RED: 24 passed, 1 failed — the new test) |
| 3 | `cmake --build build --target SessionSchedulerTest zene -j4 > …/logs/build-2-green.log 2>&1` | 0 |
| 4 | `cd build/tests && ctest -R 'SessionScheduler' --output-on-failure > …/logs/test-2-green.log 2>&1` | 8 — `SessionSchedulerRenderTest` was **Not Run** because its executable had not been built in this tree yet; `SessionSchedulerTest` passed |
| 5 | `cmake --build build --target SessionSchedulerRenderTest SessionPlaybackTest -j4 > …/logs/build-3-family.log 2>&1` | 0 |
| 6 | `cd build/tests && ctest -R 'SessionScheduler' --output-on-failure > …/logs/test-3-family.log 2>&1` | 0 (2/2) |
| 7 | `cd build/tests && ctest -R '^(SessionSchedulerTest\|SessionSchedulerRenderTest\|SessionPlaybackTest)$' --output-on-failure > …/logs/test-5-family-plus-playback.log 2>&1` | 0 (3/3) |
| 8 | `git diff 3436a808b6 -- src/core/SessionScheduler.cpp > …/logs/fix.patch` | 0 (64-line patch: the whole fix) |
| 9 | `git apply -R …/logs/fix.patch` | 0 (product change reverted, test kept — file back to the original `:219` expression) |
| 10 | `cmake --build build --target SessionSchedulerTest -j4 > …/logs/build-7-red-final.log 2>&1` | 0 |
| 11 | `cd build/tests && ctest -R '^SessionSchedulerTest$' --output-on-failure > …/logs/test-9-red-final.log 2>&1` | **8** (24 passed, 1 failed — only `repeatRetriggerStopsAtTheEndOfTheTickRange`) |
| 12 | `git apply …/logs/fix.patch` | 0 |
| 13 | `cmake --build build --target SessionSchedulerTest zene -j4 > …/logs/build-8-green-final.log 2>&1` | 0 |
| 14 | `cd build/tests && ctest -R '^(SessionSchedulerTest\|SessionSchedulerRenderTest\|SessionPlaybackTest)$' --output-on-failure > …/logs/test-10-green-final.log 2>&1` | 0 (3/3) |
| 15 | `FEATURE_CHECK_LOG_DIR=…/logs/feature-check-3 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/logs/feature-check-3.log 2>&1` | 0 — `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Earlier runs of the same cycle on the first (inline-guard) version of the fix are kept for the record: `build-4-red-mutation.log`,
`test-6-red-mutation.log` (EXIT 8), `build-5-green-reapply.log`, `test-7-green-reapply.log` (EXIT 0),
`submit-check-1.log` (FAIL: complexity CCN 11 — the reason for the helper), `feature-check-3.log` (all gates PASS with
the helper). Intermediate `build-6-helper.log` / `test-8-helper-green.log` (EXIT 0) are the first run of the helper
version.

Environment note: `tests/complexity-gate.sh` needs `lizard`, which this box's Python does not have and cannot install
system-wide (externally-managed environment: `EXIT=2`, `…/logs/complexity-pre.log`). I installed `lizard 1.26.1` into a
throwaway venv outside the worktree (`$TMPDIR/lizard-venv`) and ran the gate and the checks with that venv first on
`PATH`. No gate, baseline, limit or test was changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted with
  `git apply -R …/logs/fix.patch` (EXIT 0), rebuilt (EXIT 0), ran `ctest -R '^SessionSchedulerTest$'`: EXIT **8**, the
  only failure being `repeatRetriggerStopsAtTheEndOfTheTickRange` (`test-9-red-final.log`). Restored with
  `git apply …/logs/fix.patch` (EXIT 0), rebuilt (EXIT 0), ran: EXIT **0**, 3/3 tests (`test-10-green-final.log`). The
  same cycle on the earlier inline-guard version gave EXIT 8 (`test-6-red-mutation.log`) and EXIT 0
  (`test-7-green-reapply.log`); the very first run, before any fix existed, was EXIT 8 (`test-1-red.log`).
- **The test is deterministic.** It injects the clock (`SessionClockContext` with `positionTicks = INT32_MAX`) and the
  slot fields (`startedTick = INT32_MAX - 100`, `retriggerTicks = 192`, `held`, `phase`) into the pure
  `advanceLaunchState()`; no wall clock, no sleeps, no threads, no engine state, no I/O.
- **The fix is at the cause and complete.** The overflowing sum was the only place the retrigger line was built; it is
  now computed in `std::int64_t` in one named helper with an explicit limit test, and behaviour at the limit is defined
  (no further retrigger; the last line that fits still fires — the second half of the test). Callers and siblings are
  listed above, including the three same-class expressions I found and left alone (Other findings) because each is a
  different decision in a different feature.
- **No collateral damage.** No persisted format or schema touched (launch state is not serialized,
  `src/core/ControlReversibilityTableSessionView.cpp:100`); no new command, no control-command change, so the
  `ControlCommandsSnapshot` canary is untouched. The 24 pre-existing slots of `SessionSchedulerTest`,
  `SessionSchedulerRenderTest` (real headless render) and `SessionPlaybackTest` pass (EXIT 0,
  `test-10-green-final.log`). The guard cannot reject a representable grid line: for in-range sums the widened value
  equals the old one.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, and the pre-fix expression at
  `src/core/SessionScheduler.cpp:219` plus the RED exit 8 are the evidence it was real.
- **Realtime.** `advanceLaunchState()` runs on the audio thread from `SessionScheduler::advanceSlots()`
  (`src/core/SessionScheduler.cpp:455`). The change adds one 64-bit add, two compares and a store — no allocation,
  free, lock, wait, log, signal or Qt call. The existing allocation probes (`audioThreadPathDoesNotAllocate`,
  `controlThreadPathDoesNotAllocate`) still measure zero allocations. TSan does not run on this box; the change
  introduces no new shared state, so there is no new race to reason about.
- **Undo.** No control command, transaction or undo code touched; launch state is not part of undo (same
  `ControlReversibilityTableSessionView.cpp:100` note). Undo depth is unchanged by this fix.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-220` ->
  `RESULT: PASS - submit`, EXIT 0, every mechanical row PASS (`…/logs/submit-check-2.log`); the gate table from
  `feature_check.py` is `RESULT: PASS`, EXIT 0 (`…/logs/feature-check-3.log`).
- **Portability (Qt 5.15 / MSVC / macOS).** Only `<cstdint>` and `<limits>` added; no Qt API, no `windows.h` macro name,
  no `std::filesystem`.

## Other findings

Not fixed here (outside this finding's expression and scope):

1. `src/core/SessionScheduler.cpp:68` — `launchTickAt` rounds up with
   `( ( positionTicks + quantum - 1 ) / quantum ) * quantum`, which overflows the same way when the position is near
   the limit; `pendingTick` can then go negative and a slot starts on an invalid line. It needs its own behaviour
   decision (fire at the last tick, or refuse the launch) and it changes `pendingTick` for every caller
   (`src/core/SessionSceneFollow.cpp:167`, `src/core/ControlCommandsSessionLaunch.cpp:87,167,237`,
   `src/core/ControlCommandsSessionShared.h:404`).
2. Same latent class in Follow Actions: `include/SessionFollow.h:300` (`eval.startedTick + followActionTicks(...)`),
   `src/core/SessionFollow.cpp:237` (`startedTick + length`), `:261` (`startedTick + step`). A wrapped negative `due`
   would read as "already due" and fire immediately, the same shape as this bug.
3. `src/core/SessionScheduler.cpp:441-443` — the free-running session clock converts an accumulating `double` to
   `tick_t` with no clamp; past the range that conversion is undefined. A free-running session for roughly 65 days at
   44.1 kHz / 120 BPM / 4/4 reaches it.
