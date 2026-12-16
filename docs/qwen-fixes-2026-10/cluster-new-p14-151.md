FIXED

new-p14-151: FIXED

# Cluster new-p14-151: "Re-locking near beat zero can jump farther than half a quantum"

## Verdict

REAL, and fixed. The round-1 false-positive claim was sent back because the code
did jump up to a whole quantum at the start of the timeline while the contract
promises at most half. This run defines an explicit boundary policy, implements
it and tests it.

## The boundary policy (product contract)

The two constraints are: the play head is a timeline tick and is never negative
(`playHeadForBeat` clamps at 0), and a re-lock lands on the session's phase grid.
When the phase-aligned position nearest the play head is before beat 0, no
position satisfies both. The policy is now:

- **At the start of the timeline, a re-lock counts in at the play head.** It holds
  (renders nothing, advances nothing) until the session's phase reaches the play
  head, then locks. The wait is at most half a quantum, because the nearest
  aligned position is at most half a quantum from the play head. The play head
  therefore never moves more than half a quantum on a re-lock, as documented.
- **Interior re-locks are unchanged**: the play head jumps to the nearest
  phase-aligned position.

The policy is stated in `include/LinkPhaseLock.h:24-36` and
`docs/LINK-SYNC.md:449-457`.

## Evidence

- **The defect (before this change).** `src/core/LinkPhaseLock.cpp:112-117` lifted
  a negative aligned target by whole quanta to the first nonnegative one. For
  quantum 4, `linkBeat=3`, `zeneBeat=0`: the nearest aligned target is -1 and the
  code jumped to 3 - three beats, where the documented bound is two.
- **The play head cannot be negative.** `src/core/LinkPhaseLock.cpp:139-140`
  clamps the beat-to-tick conversion to `[0, tick_t::max()]`; the negative case is
  pinned by `tests/src/core/LinkPhaseLockTest.cpp:276-285`. Link itself only
  guarantees the phase property for non-negative beat values
  (`src/3rdparty/ableton-link/link/include/ableton/Link.hpp:266-272`).
- **RED (test first, product unchanged).** `test-1-red.log`:
  `FAIL! : LinkPhaseLockTest::aReLockAtTheTimelineStartHoldsInsteadOfSkippingAQuantum()`
  `Actual (first.action): 2`, `Expected (PhaseAction::Hold): 0`, at
  `LinkPhaseLockTest.cpp(339)`; `Totals: 20 passed, 1 failed`.
- **GREEN (with the fix).** `test-2-green.log`: `LinkPhaseLockTest ... Passed`;
  `test-3-green-slots.log`: the new slot, the interior seek slot and the
  allocation slot all PASS, `allocations=0 over 64 periods`.
- **Step 4b (product patch reversed).** `fix.patch` is
  `git diff -- src/core/LinkPhaseLock.cpp include/LinkPhaseLock.h`; reversing it
  (`git apply -R`, EXIT 0) and rebuilding made the new slot FAIL again
  (`test-4-reverted-red.log`: `Actual (first.action): 2`,
  `Expected (PhaseAction::Hold): 0`, TEST_EXIT 1). Restoring it
  (`git apply`, EXIT 0) and rebuilding made it PASS
  (`test-5-restored-green.log`, TEST_EXIT 0).

## The fix

`src/core/LinkPhaseLock.cpp:106-125`, `PhaseLock::relock`:

- `:110` still rounds `m_offset` to the phase-aligned target nearest the play head.
- `:112-123` replaces the old "lift by whole quanta" with the boundary policy:
  when the aligned target is negative, the lock clears `m_locked`, sets
  `m_holdAt` to the play head and returns `PhaseAction::Hold` with `moveBeats 0`.
  The existing count-in logic in `step()` (`:94-101`) then holds until the target
  reaches the play head and locks. No new state, no new branch outside the
  function.
- `:124` is the unchanged interior Jump.

`include/LinkPhaseLock.h`: the model comment now states the boundary policy
(`:24-36`) and `PhaseLockOutput::targetBeat` notes it can be negative during that
count-in (`:92`). `docs/LINK-SYNC.md:449-457` records the same rule.

### Callers and siblings checked

- `relock()` has one caller, `step()` (`src/core/LinkPhaseLock.cpp:102`); `step()`
  has one product caller, `LinkAudioFollower::lockPeriod`
  (`src/core/LinkAudioFollower.cpp:321`). The output is consumed by
  `apply()`/`jumpTo()` (`src/core/LinkAudioFollower.cpp:333-342`, `:86-91`); a
  `Hold` never reaches them (`Song.cpp:496-500` renders nothing on Hold).
- `arm()`/`reset()`/`nudge()`/`playHeadForBeat()` are unchanged; the local-start
  count-in (`aLocalStartCountsInToTheSessionsPhase`) and the interior seek
  (`aSeekReLocksToTheNearestAlignedPosition`) still pass.
- No declaration changed, no save format, project loader, command, undo step or
  settings value is touched. Both product files are fork files already listed in
  `tests/fork-sources.txt` (no registration change).

## Test matrix

| Path | Input | Expected | Test |
|---|---|---|---|
| failure (the finding) | q4, link 3, zene 0, sync on while playing | Hold, target -1, move 0, not locked | `aReLockAtTheTimelineStartHoldsInsteadOfSkippingAQuantum` (RED before, GREEN after) |
| exhaustion | link 3.5, zene 0 | still Hold, move 0 | same test |
| release | link 4.0, zene 0 | Nudge, move 0, locked | same test |
| normal interior re-lock | link 3, zene 16.3 after locking at 0 | Jump to 15.0, move -1.3 | `aSeekReLocksToTheNearestAlignedPosition` (assertion added) |
| normal count-in | link 1.5, zene 0, started | Hold until link 4.0 | `aLocalStartCountsInToTheSessionsPhase` (passes) |
| reconfiguration | sync on at beat 5, session 2.25 | Jump to 6.25 | `switchedOnWhilePlayingReLocksInPlace` (passes) |
| audio thread | 64 follower periods incl. a seek/jump | 0 allocations | `theFollowerPeriodDoesNotAllocate` (passes) |
| platform | pure `<cmath>`/`<algorithm>` arithmetic, no Qt or platform API | builds and runs here | build logs |

## Commands and exit codes

Every command was run from the worktree with the output in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-151.r2/logs/`.

| Step | Command | Exit | Log |
|---|---|---:|---|
| build RED | `cmake --build build --target LinkPhaseLockTest -j4` | 0 | build-1-red.log |
| test RED | `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` | **8** | test-1-red.log |
| build GREEN | `cmake --build build --target LinkPhaseLockTest zene -j4` | 0 | build-2-green.log |
| test GREEN | `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` | 0 | test-2-green.log |
| slots GREEN | `cd build/tests && ./LinkPhaseLockTest aReLockAtTheTimelineStartHoldsInsteadOfSkippingAQuantum aSeekReLocksToTheNearestAlignedPosition theFollowerPeriodDoesNotAllocate` | 0 | test-3-green-slots.log |
| 4b patch | `git diff -- src/core/LinkPhaseLock.cpp include/LinkPhaseLock.h > .../fix.patch` | 0 | fix.patch |
| 4b reverse | `git apply -R .../fix.patch` | 0 | - |
| build reverted | `cmake --build build --target LinkPhaseLockTest -j4` | 0 | build-3-reverted.log |
| test reverted | `cd build/tests && ./LinkPhaseLockTest aReLockAtTheTimelineStartHoldsInsteadOfSkippingAQuantum` | **1** | test-4-reverted-red.log |
| 4b restore | `git apply .../fix.patch` | 0 | - |
| build restored | `cmake --build build --target LinkPhaseLockTest zene -j4` | 0 | build-4-restored.log |
| test restored | `cd build/tests && ./LinkPhaseLockTest aReLockAtTheTimelineStartHoldsInsteadOfSkippingAQuantum` | 0 | test-5-restored-green.log |
| build family | `cmake --build build --target LinkAudioStreamTest LinkAudioCodecTest AbletonLinkSessionTest AbletonLinkAllocatorTest AbletonLinkContextStopTest AbletonLinkWorkDispatcherTest AbletonLinkEsp32RunnerTest AbletonLinkInteropTest ControlLinkCommandsTest -j4` | 0 | build-5-family.log |
| test family | `cd build/tests && ctest -R '^(LinkPhaseLockTest\|LinkAudioStreamTest\|LinkAudioCodecTest\|AbletonLinkSessionTest\|AbletonLinkAllocatorTest\|AbletonLinkContextStopTest\|AbletonLinkWorkDispatcherTest\|AbletonLinkEsp32RunnerTest\|AbletonLinkInteropTest\|ControlLinkCommandsTest)$' --output-on-failure` | 0 | test-7-family.log - 10/10 passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | feature-check-1.log - `RESULT: PASS` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it.** Yes: `git apply -R fix.patch` (EXIT 0), rebuild (EXIT 0),
  `./LinkPhaseLockTest aReLockAtTheTimelineStartHoldsInsteadOfSkippingAQuantum`
  → **EXIT 1** (`Actual (first.action): 2` vs `Hold: 0`); `git apply fix.patch`
  (EXIT 0), rebuild (EXIT 0), same command → **EXIT 0**. Before any fix,
  `ctest -R '^LinkPhaseLockTest$'` was EXIT 8.
- **The test is deterministic.** It injects plain doubles into
  `PhaseLockInput` (`at()`: quantum 4, link beats 3.0/3.5/4.0, play head 0.0,
  period 0.0116) and compares exactly representable values (-1.0, 0.0). No clock,
  thread, sleep, file, network or engine is involved; `PhaseLock` is pure
  arithmetic.
- **The fix is at the cause and complete.** The cause was the unconditional lift
  in `relock()`; it is replaced by the boundary policy. The one caller (`step`),
  the one product caller (`lockPeriod`), the output consumer (`apply`/`jumpTo`)
  and the conversion (`playHeadForBeat`) were checked; the interior re-lock and
  the count-in paths are unchanged and pass.
- **No collateral damage.** No save format, project loader, command, undo step or
  settings value is touched; old projects load as before. The change only alters
  the boundary re-lock (previously a forward jump, now a hold) and leaves every
  interior re-lock bit-identical (`aSeekReLocksToTheNearestAlignedPosition`).
- **FALSE-POSITIVE evidence** - not claimed; the verdict is FIXED, with the RED
  run above.

## Other findings

- **`PhaseLock::relock` reports a stale `errorBeats` on an interior Jump.**
  `src/core/LinkPhaseLock.cpp:124` returns `target - in.zeneBeat` using the
  `target` from before `:110` changed `m_offset`, while `targetBeat`/`moveBeats`
  use the final `aligned`. With `m_offset = 8`, `linkBeat = 3`, `zeneBeat = 0`:
  `target = 11`, final `aligned = 3`, but `errorBeats = 11` (surfaced as
  `audio.last_error_beats`, `src/core/LinkAudioFollower.cpp:322`,
  `src/core/ControlCommandsLink.cpp:79`). Not fixed here: a diagnostics
  inconsistency outside this finding.
- **The "at most half a quantum" wording in `docs/KNOWN-LIMITATIONS.md:1080-1081`**
  could mention the start-of-timeline count-in as well; it is not wrong (a seek
  still lands within half a quantum) but less precise than the two updated
  documents.
