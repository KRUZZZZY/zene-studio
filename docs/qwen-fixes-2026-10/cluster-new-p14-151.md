FALSE-POSITIVE

new-p14-151: FALSE-POSITIVE

# Cluster new-p14-151: "Re-locking near beat zero can jump farther than half a quantum"

## Verdict

FALSE-POSITIVE. The reported arithmetic is real, but it is not a defect. A re-lock
puts the play head on the phase-aligned position nearest it; when that position is
negative the play head cannot go there (it is a timeline tick, clamped at 0), so the
code lifts the target by the smallest whole number of quanta to the nearest
nonnegative phase-aligned position. That is the closest position satisfying both
invariants. The documented "at most half a quantum" is the interior-case contract
and cannot hold at the lower boundary of a nonnegative timeline; that is a wording
gap, not a code bug. No product code was changed.

## Evidence (file:line, read this session)

- **The code.** `src/core/LinkPhaseLock.cpp:106-119` (`PhaseLock::relock`):
  - `:110` rounds the offset to the phase-aligned target nearest the play head:
    `m_offset += in.quantum * std::round((in.zeneBeat - target) / in.quantum);`
  - `:111` forms `aligned = in.linkBeat + m_offset`.
  - `:112-117` is the branch the finding names: when `aligned < 0.0`, it adds
    `ceil(-aligned / in.quantum)` whole quanta. After `:110`, `aligned` is in
    `[-quantum/2, 0)`, so that ceil is exactly 1: the result is the SMALLEST
    nonnegative phase-aligned position, i.e. the nearest reachable one.
- **The play head is nonnegative by contract.**
  `src/core/LinkPhaseLock.cpp:128-139` (`playHeadForBeat`), `:135-136`:
  `std::clamp(std::max(0.0, beats) * TicksPerBeat, 0.0, LastTick)`.
  `include/LinkPhaseLock.h:92-103` defines `PlayHead` and says the follower's
  re-lock Jump applies this conversion. `tests/src/core/LinkPhaseLockTest.cpp:276-285`
  pins it: `playHeadForBeat(-3.0, ...)` is tick 0 with frame offset 0.
- **The phase model itself only holds for nonnegative beats.**
  `src/3rdparty/ableton-link/link/include/ableton/Link.hpp:266-272`:
  "For non-negative beat values, the following property holds:
  fmod(beatAtTime(t, q), q) == phaseAtTime(t, q)". A negative play head is outside
  the phase model, not merely outside Zene's tick range.
- **A re-lock has no count-in.** `docs/LINK-SYNC.md:449-452`: "an error above 1/8
  beat ... re-locks to the phase-aligned position nearest the play head and jumps
  there ... Sync switched on while the song plays re-locks the same way, without a
  count-in." Returning `Hold` at the boundary would be a count-in and would stop
  rendering for up to half a quantum.
- **The lower bound is a deliberate earlier decision.**
  `docs/qwen-fixes-2026-10/cluster-new-p9-221-port.md:60-75` (the p9-221 fix) kept
  the existing `std::max(0.0, beats)` lower bound, moved the conversion to
  `playHeadForBeat` and clamped the upper end. `:60` says the earlier lower bound is
  kept; `:114` says "a negative target still lands on tick 0".
- **The finding's numbers, through the public API.** `PhaseLock lock;
  lock.step(at(3.0, 0.0))` (`at()` is `tests/src/core/LinkPhaseLockTest.cpp:77-86`;
  `started=false` is "sync switched on while the song plays", `include/LinkPhaseLock.h:24-25`):
  `arm()` (`src/core/LinkPhaseLock.cpp:70-80`) gives `startBeat = nextPhaseMatch(3, 0, 4) = 1`
  and `m_offset = 0`; `target = 3`; `|3 - 0| > JumpBeats` (`:102`) enters `relock`;
  `:110` gives offset `-4` and `aligned = -1`; `:112-117` lifts to offset 0 and
  `aligned = 3`; the output is `Jump` to 3. So the finding's "jumps forward three
  beats" is correct - and it is exactly the nearest nonnegative aligned position.

## Why the alternatives are worse

| Policy when the nearest aligned target is negative | Consequence |
|---|---|
| Return the negative target (remove `:112-117`) | `playHeadForBeat` clamps it to tick 0 (`:135-136`); the next period computes the same negative target and jumps to 0 again, replaying the first period until the session catches up - an audible stutter for up to half a quantum. |
| `Hold` at the play head until the target becomes nonnegative | Contradicts `docs/LINK-SYNC.md:449-452` ("without a count-in") and stops audio for up to half a quantum on a seek/xrun/sync-on. |
| Current: lift to the smallest nonnegative aligned position | Preserves phase alignment, never stalls, and is the minimum-distance choice under both invariants. |

The finding's own `difficulty: needs_context` is this conflict. I resolved it in
favour of the two constraints the code and docs already require (nonnegative play
head, no count-in on re-lock), which leaves the current behaviour as the answer.

## Commands and exit codes

All from the worktree, output in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-151.r1/logs/`:

| Command | Exit | Log |
|---|---|---|
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` (before building) | 8 | test-1-baseline.log - `Not Run`: the binary did not exist yet, a build-tree state, not a failure |
| `cmake --build build --target LinkPhaseLockTest -j4` | 0 | build-1-baseline.log |
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` | 0 | test-2-baseline.log - `1/1 Test #733: LinkPhaseLockTest ... Passed`, `100% tests passed out of 1` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | feature-check-1.log - all eight gates PASS, `RESULT: PASS` |

`git status --short` was clean before this report; the only file this session adds is
this report.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Not applicable: the verdict is FALSE-POSITIVE and no product change was made, so
  there is no patch to reverse. No test was added; a test of unchanged behaviour
  would pass without a fix and prove nothing.
- **The test is deterministic.** Not applicable - no test was added. The evidence
  is exact double arithmetic from hand-worked values (3.0, 0.0, 4.0) and the
  existing deterministic `LinkPhaseLockTest` (exit 0 above).
- **The fix is at the cause and complete.** There is no fix. The one caller of
  `relock` is `step` (`src/core/LinkPhaseLock.cpp:102`); the one product caller of
  `step` is `LinkAudioFollower::lockPeriod` (`src/core/LinkAudioFollower.cpp:321`),
  whose only consumer of the target is `apply`/`jumpTo`
  (`src/core/LinkAudioFollower.cpp:333-342`, `:86-91`). All of them go through
  `playHeadForBeat`, so the nonnegative rule is enforced consistently at every
  caller.
- **No collateral damage.** No product file, save format, project loader or
  settings value is touched; nothing has to be re-registered and no limit is added.
- **If your verdict is FALSE-POSITIVE: the code/contract that shows it.**
  `src/core/LinkPhaseLock.cpp:110-117` (nearest, then the minimal lift),
  `src/core/LinkPhaseLock.cpp:135-136` (play head clamped at 0),
  `src/3rdparty/ableton-link/link/include/ableton/Link.hpp:266-272` (phase property
  only for nonnegative beats) and `docs/LINK-SYNC.md:449-452` (no count-in on
  re-lock).
- **Realtime, undo and commands.** No code changed, so nothing new runs on the
  audio thread and no undo step or control command is touched.

## Other findings

- **`PhaseLock::relock` reports a stale `errorBeats`.** `src/core/LinkPhaseLock.cpp:118`
  returns `target - in.zeneBeat` using the `target` parameter from before `:110`
  changed `m_offset`, while `targetBeat`/`moveBeats` use the final `aligned`. With
  `m_offset = 8`, `linkBeat = 3`, `zeneBeat = 0`: `target = 11`, final `aligned = 3`,
  but `errorBeats = 11`. It is surfaced as `audio.last_error_beats`
  (`src/core/LinkAudioFollower.cpp:322`, `src/core/ControlCommandsLink.cpp:79`).
  Not fixed here: it is a diagnostics inconsistency outside this finding's jump
  behaviour.
- **The "at most half a quantum" wording has no boundary exception.**
  `include/LinkPhaseLock.h:31-32`, `docs/LINK-SYNC.md:309-312` and
  `docs/KNOWN-LIMITATIONS.md:1080-1081` could state that at the start of the
  timeline the target is lifted to the first nonnegative aligned position. A
  doc-only follow-up; not changed here because it would be a product-file change
  outside this verdict.
