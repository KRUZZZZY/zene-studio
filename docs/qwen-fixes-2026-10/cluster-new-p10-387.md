FIXED

# Cluster new-p10-387 — Scene Follow Action deadlines can overflow

Finding (Luna patrol, historical line `src/core/SessionSceneFollow.cpp:237`): the initial
scene-follow deadline and each subsequent deadline are computed by adding signed tick
values without overflow checks; near the maximum tick the deadline wraps negative and the
chain fires incorrectly or stops progressing.

## Verdict and evidence

**REAL.** Before the fix the two scene deadlines were

```cpp
m_sceneFollowNext = m_sceneStartTick + step;                       // dueScenePlan, :251 before
m_sceneFollowNext += followActionTicks( *plan, ctx.ticksPerBar );  // evaluateSceneFollow, :229 before
```

`tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), so both operands are 32-bit and the
sum overflows (undefined behaviour; the built binary wraps it) when a row starts within one
step of `INT32_MAX`. A wrapped negative deadline then reads as due at every position
(`ctx.positionTicks >= m_sceneFollowNext`, `dueScenePlan` before), so:

- a row launched at `INT32_MAX - 100` on a one-bar (192-tick) chain fired on the next period
  instead of never (its true deadline is past the last representable tick);
- a chain whose deadline landed exactly on `INT32_MAX` fired there, then its next deadline
  wrapped negative and it fired on *every* following audio period instead of stopping.

The RED runs show exactly that numbers-shaped failure (see Commands):

- `SessionFollowTest::followDeadlinePastTheLastTickDoesNotFire`: actual outcome `3`
  (`SwitchScene`) where `0` (`None`) is required, `tests/src/core/SessionFollowTest.cpp:449`;
- cell engine tests: `followFires()` actual `1` vs `0`, and actual `4` vs `2`
  (`SessionFollowTest.cpp:477`, `:504`);
- `SessionSceneFollowTest::aSceneDeadlinePastTheLastTickDoesNotFire`: actual
  `sceneFollowFires() == 1` vs `0` (`SessionSceneFollowTest.cpp:200`);
- `SessionSceneFollowTest::aSceneChainStopsAfterTheLastRepresentableDeadline`: actual `4`
  vs `2` (`SessionSceneFollowTest.cpp:229`).

`logs/test-1-red.log` and the mutation re-run `logs/test-4-red-mutation.log` both EXIT 8 with
only the five new tests failing; every pre-existing test in both suites passed in the same runs.

## The fix

Checked wider arithmetic, with the behaviour at the limit defined: a deadline past the last
representable tick is simply unreachable (the clock it is compared against is also a
`tick_t`), so the chain does not fire past the range — the slot/row keeps playing. A deadline
landing exactly on `INT32_MAX` still fires, once.

- `include/SessionFollow.h:206-209` — new `followDeadlineTick(startTick, stepTicks)`
  returning the sum in `std::int64_t`, with the reasoning in its comment. No branch added.
- `include/SessionFollow.h:315-317` — `decideFollowFire` compares the position against that
  wide due value instead of a wrapped `tick_t` sum.
- `include/SessionScheduler.h:479` and `:583` — the two deadline stores
  (`ActiveSlot::followNextTick`, `SessionScheduler::m_sceneFollowNext`) are now
  `std::int64_t`. These are audio-thread-only state, never serialised.
- `src/core/SessionSceneFollow.cpp:254` — the initial scene deadline uses
  `followDeadlineTick(m_sceneStartTick, step)`; `:257` compares in 64 bits; `:232` advances
  the wide store by one step; `:231` casts the (due, therefore in-range) deadline back to
  `tick_t` for the fire report exactly as before.
- `src/core/SessionFollow.cpp:264` and `:267` — the cell sibling does the same
  (`followDeadlineTick(slot.state.startedTick, step)`, 64-bit compare); `:310` advances the
  wide store; `actionTime` (`:63-68`) takes the wide value and casts the due deadline back.

Wide storage cannot run away: a deadline is advanced only in an evaluation where the clock
has already reached it, so an advanced deadline is at most one step past `INT32_MAX` and the
next advance would first require reaching that unreachable value. For every sum that fits in
`tick_t` the wide result equals the old value bit-for-bit, so in-range behaviour is unchanged.

## Callers and siblings checked

- Scene path named by the finding: initial (`SessionSceneFollow.cpp:254`), due compare
  (`:257`), subsequent advance (`:232`) — all three now wide.
- Cell path, same pattern, same fix: initial (`SessionFollow.cpp:264`), compare (`:267`),
  subsequent advance (`:310`).
- The pure decision both paths call: `decideFollowFire` (`SessionFollow.h:315-317`) — without
  this a past-range start would still read as due inside the decision even though the
  scheduler gating was fixed; covered by the pure test.
- Producers of a follow deadline: only those two scheduling sites plus the decision; the
  reporting callers (`ControlCommandsSessionFollow.cpp`,
  `ControlCommandsSessionSceneFollow.cpp`) read only the step, never a deadline sum.
- `firedAt` casts (`SessionSceneFollow.cpp:231`, `SessionFollow.cpp` `actionTime`): each is
  reached only after the due gate passed, i.e. position ≥ deadline with position a `tick_t`,
  and step > 0 was checked by the caller, so the deadline lies inside `tick_t` and the cast
  is exact.

## Test matrix

| path | what proves it | test | result |
| --- | --- | --- | --- |
| normal | chains still fire on their action time/move rows/stop (unchanged path) | pre-existing suites `SessionFollowTest`, `SessionSceneFollowTest`, `SessionSchedulerTest`, `SessionArrangementRecordTest`, `SessionPlaybackTest` | PASS (`test-3-family.log`, `test-5-green-mutation.log`, EXIT 0, 5/5) |
| failure (initial deadline) | row/cell starting 100 ticks before the end never fires, keeps playing its scene, no period repeats it | `SessionSceneFollowTest::aSceneDeadlinePastTheLastTickDoesNotFire`, `SessionFollowTest::aCellDeadlinePastTheLastTickDoesNotFire` | FAIL before (fires 1 vs 0), PASS after |
| boundary + subsequent advance | deadline exactly at `INT32_MAX` fires; the advance past it stops the chain (refused chains keep their schedule, so this isolates the `+= step` path) | `…ChainStopsAfterTheLastRepresentableDeadline` (scene and cell) | FAIL before (4 vs 2 fires), PASS after (2) |
| pure decision | past-range due is `None`/unselected; exactly-at-max due fires; one tick early is `None` | `SessionFollowTest::followDeadlinePastTheLastTickDoesNotFire` | FAIL before (SwitchScene vs None), PASS after |
| reconfiguration | no reconfiguration path touches the deadline arithmetic (step already comes from the installed plan each period; deadlines re-derive from the wide store) | — (same code path as above; no format/command change) | n/a |
| audio-thread constraints | pure 64-bit add/compare and a store; existing allocation probes still measure zero | `audioThreadPathDoesNotAllocateWhileFollowing`, `theAudioPathDoesNotAllocateWithASceneChainFiring` | PASS both runs |
| platform build | only `<cstdint>`/`std::int64_t`, no Qt API; builds in `zene` plus all five test targets | `build-2-green.log`, `build-5-green-mutation.log` | EXIT 0 |

## No collateral damage

- Persistence: no saved format changed. The wide stores are audio-thread launch state, and
  what is serialised for follow actions is the `FollowAction` entries in the session model,
  untouched. Old projects load and save exactly as before (the round-trip tests in
  `SessionSceneFollowTest` pass unchanged).
- No caller can be rejected by a new limit: there is no refusal. A past-range deadline is
  not an error, it is unreachable, and every representable deadline (including exactly
  `INT32_MAX`) still fires, proven by the boundary halves above.
- No control command added or changed, no undo path touched — the
  `ControlCommandsSnapshot` canary is untouched; undo depth is unchanged.
- Realtime: the changed code is integer arithmetic on existing fixed storage. No allocation,
  free, lock, wait, log or Qt call is added on the audio thread. Local TSan does not run on
  this box; the change adds no shared state (the stores stay audio-thread-owned plain
  values), so no new race is introduced.

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-387.r1/logs/`. Builds with `-j4`;
worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-387`,
pre-fix base commit `8e48d6bd35`.

| # | command | exit |
| --- | --- | --- |
| 1 | `cmake --build build --target SessionFollowTest SessionSceneFollowTest -j4 > …/logs/build-1-red.log 2>&1` | 0 |
| 2 | `cd build/tests && ctest -R '^(SessionFollowTest\|SessionSceneFollowTest)$' --output-on-failure > …/logs/test-1-red.log 2>&1` | **8** (5 new tests fail, all pre-existing pass) |
| 3 | `cmake --build build --target SessionFollowTest SessionSceneFollowTest zene -j4 > …/logs/build-2-green.log 2>&1` | 0 |
| 4 | `cd build/tests && ctest -R '^(SessionFollowTest\|SessionSceneFollowTest)$' --output-on-failure > …/logs/test-2-green.log 2>&1` | 0 |
| 5 | `cmake --build build --target SessionSchedulerTest SessionArrangementRecordTest SessionPlaybackTest -j4 > …/logs/build-3-family.log 2>&1` | 0 |
| 6 | `cd build/tests && ctest -R '^(…\|SessionSchedulerTest\|SessionArrangementRecordTest\|SessionPlaybackTest)$' --output-on-failure > …/logs/test-3-family.log 2>&1` | 0 (5/5) |
| 7 | `git diff -- include/SessionFollow.h include/SessionScheduler.h src/core/SessionFollow.cpp src/core/SessionSceneFollow.cpp > …/logs/fix.patch` | 0 (138 lines) |
| 8 | `git apply -R …/logs/fix.patch` | 0 |
| 9 | `cmake --build build --target SessionFollowTest SessionSceneFollowTest -j4 > …/logs/build-4-red-mutation.log 2>&1` | 0 |
| 10 | `cd build/tests && ctest -R '^(SessionFollowTest\|SessionSceneFollowTest)$' --output-on-failure > …/logs/test-4-red-mutation.log 2>&1` | **8** (only the 5 new tests fail) |
| 11 | `git apply …/logs/fix.patch` | 0 |
| 12 | `cmake --build build --target SessionFollowTest SessionSceneFollowTest zene -j4 > …/logs/build-5-green-mutation.log 2>&1` | 0 |
| 13 | `cd build/tests && ctest -R '^(…5 suites…)$' --output-on-failure > …/logs/test-5-green-mutation.log 2>&1` | 0 (5/5) |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > …/logs/feature-check-1.log 2>&1` | 0 — `RESULT: PASS`, all 8 gates PASS |
| 15 | `python3 …/submit_check.py <worktree> new-p10-387 > …/logs/submit-check-1.log 2>&1` (pre-commit) | 1 — expected: nothing committed yet and this report missing; gates row already PASS |
| 16 | `python3 …/submit_check.py <worktree> new-p10-387 > …/logs/submit-check-2.log 2>&1` (after commit) | 0 — `RESULT: PASS - submit`, every mechanical row PASS; the five ASK items are answered in Self-check above |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted with `git apply -R …/logs/fix.patch` (EXIT 0), rebuilt (EXIT 0), ran the two suites:
  EXIT **8**, only the five new tests failing (`test-4-red-mutation.log`). Restored with
  `git apply …/logs/fix.patch` (EXIT 0), rebuilt incl. `zene` (EXIT 0), ran the five-suite
  family: EXIT **0** (`test-5-green-mutation.log`). The first RED run before any fix existed
  was likewise EXIT 8 (`test-1-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  The tests inject the scheduler clock directly: `SessionClockContext` positions
  `INT32_MAX - 100`, `INT32_MAX - 192`, `INT32_MAX` via `clock()`/`clockAt()` and call
  `processAudio` a fixed number of times; the pure test drives `decideFollowFire` with
  `startedTick`/`positionTicks` fields. No timers, sleeps, threads, engine or I/O.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
  The deadline is built in exactly three places — scene schedule
  (`SessionSceneFollow.cpp:254`), cell schedule (`SessionFollow.cpp:264`) and the pure
  decision (`SessionFollow.h:315`) — plus the two subsequent advances (`SessionSceneFollow.cpp:232`,
  `SessionFollow.cpp:310`) and compares (`SessionSceneFollow.cpp:257`,
  `SessionFollow.cpp:267`). All now use the one wide helper / wide store. Reporting callers
  read only the step. The casts back to `tick_t` are gated by the due check (see Callers).
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
  No serialised format, schema or control command changed; the round-trip and socket tests
  pass unchanged. No limit was added that refuses anything: a past-range deadline is
  unreachable rather than refused, and the last representable deadline (`INT32_MAX`) still
  fires — asserted in all three boundary tests. For in-range sums the wide value equals the
  old `tick_t` value, so no legitimate caller changes behaviour.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  Not applicable — the verdict is FIXED. It was real: the pre-fix expressions at
  `src/core/SessionSceneFollow.cpp:251`/`:229` (before the fix) plus the RED exit 8 above are
  the evidence.

## Other findings

Not fixed here (different features/decisions, noted for their own clusters):

1. `src/core/SessionFollow.cpp` `afterLaunchEvents` — a fixed-length audio cell's stop line
   is still `slot.state.startedTick + length` in `tick_t`. Same overflow shape, but it is the
   SessionAudioRecorder stop deadline, not a Follow Action deadline; what should happen at
   the limit there (stop at the last tick vs never) is its own decision.
2. `src/core/SessionScheduler.cpp:68` — `launchTickAt` rounds up with
   `(positionTicks + quantum - 1) / quantum * quantum` in `tick_t`; a position within one
   quantum of the limit wraps its launch line. Launch-quantisation behaviour, not follow
   deadlines; already flagged in `docs/qwen-fixes-2026-10/cluster-new-p16-220.md`.
3. `src/core/SessionScheduler.cpp:442-443` — the free-running session clock converts an
   accumulating double to `tick_t` with no clamp. Also already flagged in that report.
