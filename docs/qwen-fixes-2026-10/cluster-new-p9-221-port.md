FIXED

# Cluster new-p9-221-port — Link re-lock can overflow the signed timeline tick type

new-p9-221-port: FIXED

Finding: "Port: Link re-lock can overflow the signed timeline tick type" (Luna patrol, no file:line given).

## Verdict and evidence

**REAL.** The re-lock Jump converted a beat from the Link session into a timeline tick with an
unchecked `static_cast<tick_t>`; a target past the last tick wrapped the play head to a negative
tick. The conversion is now clamped to `[0, tick_t::max()]`.

The tick type is signed 32 bit: `include/LmmsTypes.h:35` — `using tick_t = std::int32_t;`. The
timeline stores exactly that (`include/Timeline.h:54`, `void setTicks(tick_t ticks, bool jumped = true)`;
`include/TimePos.h:95`, `void setTicks(tick_t ticks) { m_ticks = ticks; }`), and it does not clamp.

Before this change the whole conversion was three lines in the follower's file-local helper
(`src/core/LinkAudioFollower.cpp:84-89` before the change):

```cpp
void jumpTo(Timeline& timeline, double beats, double framesPerTick)
{
	const double ticks = std::max(0.0, beats) * TicksPerBeat;
	const double whole = std::floor(ticks);
	timeline.setTicks(static_cast<tick_t>(whole));
	timeline.setFrameOffset(static_cast<float>((ticks - whole) * framesPerTick));
}
```

`beats` is `PhaseLockOutput::targetBeat`, and `PhaseLock::relock` computes it as the phase-aligned
position NEAREST the play head — but it only guards the LOWER end (`src/core/LinkPhaseLock.cpp:104-117`,
the `aligned < 0.0` branch at `:110-115`); nothing guards the top. So the target can be up to half a
quantum (2 beats = 96 ticks) **past** the play head, and the cast at `static_cast<tick_t>(whole)` is
undefined behaviour once that exceeds `2147483647`.

Reachability of the state that needs it: the play head itself may legally sit ON the last tick, because
the agent command `transport.seek` validates its argument up to exactly `0x7fffffff`
(`src/core/ControlCommandsTransport.cpp:217`, `integerProperty(0, 0x7fffffff)`), its handler forwards the
value unchanged (`:231`, `setTransportPosition` at `:49-58` → `song->setPlayPos(ticks)` →
`Song::setPlayPos` at `include/Song.h:372-375` → `Timeline::setTicks`), and no layer clamps it.
Play from there with Link engaged and playing, and the first period whose phase alignment rounds upward
asks for a target one to 96 ticks beyond the last tick: the cast wrapped it to `-2147483648`, i.e. the
play head jumped from the end of the timeline to `INT32_MIN`, out of range in the other direction. That
is what the regression test reproduces (RED below prints exactly `wrapped the play head to tick -2147483648`).

The magnitude of a Link beat is not this instance's to trust: `ableton::link::Timeline::toBeats` is
`beatOrigin + tempo.microsToBeats(time - timeOrigin)` (`src/3rdparty/ableton-link/link/include/ableton/link/Timeline.hpp:44-46`)
with `beatOrigin` a `double` that arrives from a peer, and `Link.hpp` states that the magnitude of a beat
value "is unique to this Link instance" (`src/3rdparty/ableton-link/link/include/ableton/link/Link.hpp:267-272`).
So a follower must never assume the beat fits a tick.

Not ALREADY-FIXED: the unclamped cast was the current code on this branch (`git log` on the file ends at
`e46946fa73`, which changed `attach()` only). Not FALSE-POSITIVE: the RED run below shows the wrap.

## Fix

The conversion moved to the module that owns the beat arithmetic, so the boundary is one place with a
deterministic test, and the clamp is applied there (the earlier `std::max(0.0, beats)` lower bound is kept):

- `include/LinkPhaseLock.h:92-103` — new `link::PlayHead` (`tick_t ticks`, `float frameOffset`) and
  `LMMS_EXPORT PlayHead playHeadForBeat(double beats, double framesPerTick);`; `:33-35` documents it as the
  one place a beat becomes a play-head position; `:60` adds `#include "LmmsTypes.h"` for `tick_t`.
- `src/core/LinkPhaseLock.cpp:126-137` — the conversion, and the clamp at `:133-134`:
  `std::clamp(std::max(0.0, beats) * TicksPerBeat, 0.0, LastTick)` with
  `LastTick = static_cast<double>(std::numeric_limits<tick_t>::max())`; `:44-45` adds the shared
  `TicksPerBeat = DefaultTicksPerBar / 4.0` constant; `:30-32` add `<limits>` and `"TimePos.h"`.
- `src/core/LinkAudioFollower.cpp:84-91` — `jumpTo` now applies `link::playHeadForBeat(...)`; the rest of
  the file (the nudge path, `playHeadBeats`, the change mailbox) is untouched.

Why a clamp rather than a refusal: the play head is a `tick_t` and the target is not representable, so the
nearest representable position is the last tick — the same clamp the rest of the fork applies to ticks
(`src/core/ControlCommandsWarp.cpp:232-234`, `src/core/ClipConsolidate.cpp:69`). Refusing the jump would
leave the phase lock re-locking every period with no effect and no state to report it.

Siblings and callers checked:

- `jumpTo` has exactly one caller, `LinkAudioFollower::apply` (`src/core/LinkAudioFollower.cpp:306-315`,
  the `PhaseAction::Jump` branch at `:308-313`); the other branch (`nudgeFrameOffset`, `:76-83`) is bounded by
  construction (never past half a frame into the next tick) and is unchanged.
- `apply` is called only from `lockPeriod` (`:302`) with `m_lock.step()`'s output (`:294`); no other producer of a
  beat-to-tick conversion exists in the Link code: `setTicks` occurs nowhere else in `src/core/*Link*` or
  `include/*Link*` (the only other tick arithmetic, `LinkSync.cpp:470-471`, widens a play head to
  `qint64` for the wire, which cannot overflow), and `AbletonLinkBridge::enginePhase`
  (`src/core/AbletonLinkBridge.cpp:204-210`) stays in `double`.
- The wider type the value flows into is `TimePos::m_ticks` (`tick_t`) and, through `setTicks`, the
  `positionJumped` / `positionChanged` signals and the readout; all now receive a value inside the range
  instead of a wrapped one.
- The local-start path (`takeChange`, `requestBeat = playHeadBeats(...)`) is bounded by the timeline's own
  ticks, so it is unchanged and needs no clamp.

## Test matrix

| Path | Case | Where | Result |
| --- | --- | --- | --- |
| normal | a beat inside the range converts exactly (1.5 ticks → tick 1 + half a tick in frames) | `LinkPhaseLockTest::reLockPositionsInsideTheTickRangeAreUnchanged` (new) | pass |
| normal | a target before the session's start still lands on tick 0 | same test (new) | pass |
| normal | the follower's live re-locks (count-in, lock, jump) still work | `theFollowerPeriodDoesNotAllocate` (existing, `jumps 1`) | pass |
| failure (the finding) | a target past `INT32_MAX` ticks clamps to the last tick instead of wrapping | `aReLockPastTheLastTickStaysOnTheTimeline` (new) | **fails without the fix (ctest exit 8), passes with it (exit 0)** |
| exhaustion | 1e9 and 1e12 beats (a peer's beat origin is a `double`, unbounded) | same test (new) | pass |
| exhaustion | 64 periods with a posted tempo, a start edge, a hold and a jump: 0 allocations | `theFollowerPeriodDoesNotAllocate` (existing) | pass, `allocations=0 over 64 periods` |
| reconfiguration | sync switched on mid-song re-locks in place; re-attach/replace a session | `switchedOnWhilePlayingReLocksInPlace`, `replacingASessionWaitsForThePeriodUsingIt`, `attachingTheSameSessionAgainDoesNotWait` (existing) | pass |
| audio thread | the new code is `std::clamp`/`std::floor` on doubles plus one struct return: no allocation, lock, wait or log | `theFollowerPeriodDoesNotAllocate` (existing) | pass, 0 allocations |
| platform | `<algorithm>`, `<cmath>`, `<limits>`, `LmmsTypes.h`, `TimePos.h` — no Qt, no POSIX, no Qt-6-only API; the header is already exported and registered | build logs below | pass |

## Regression test

`tests/src/core/LinkPhaseLockTest.cpp:204` — `aReLockPastTheLastTickStaysOnTheTimeline()`: for the last
beat the tick type can hold (plus 1 beat, plus 1000 beats) and for 1e9 / 1e12 beats, it asserts the
conversion never produces a negative tick, lands on `std::numeric_limits<tick_t>::max()`, and has no frame
offset. `tests/src/core/LinkPhaseLockTest.cpp:223` — `reLockPositionsInsideTheTickRangeAreUnchanged()`
guards the other direction: the values a normal re-lock asks for are unchanged (exact tick and frame
offset, and a negative target still lands on tick 0), so the clamp cannot swallow legitimate callers.

Determinism: the tests inject the beat and the frames-per-tick as plain arguments — no clock, no thread,
no engine, no session, no sleep, and no dependence on the session's phase. Three consecutive runs of the
binary: exit 0 each (`test-10-repeat-1..3.log`).

The conversion is product code that the test needs to compile (the fix's behavioural hunk is the clamp
only), so the RED proof reverts the clamp hunk, not the whole product diff — the same shape as the
sibling cluster `new-p9-220` (`docs/qwen-fixes-2026-10/cluster-new-p9-220.md`). `fix.patch` is the
`buggy → fixed` hunk; `git apply -R` is the revert.

## Commands and exit codes

All from the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-221-port`
(branch `bugs/qwen-new-p9-221-port-port`, base `23cd3568d9a36b46186ada831ed4f536e29749f2`);
logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-221-port.r2/logs`.

| Command | Exit | Log |
| --- | --- | --- |
| `cmake --build build --target LinkPhaseLockTest -j4` (baseline, before any edit) | 0 | build-1-baseline.log |
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` (baseline) | 0 | test-1-baseline.log |
| `cmake --build build --target LinkPhaseLockTest -j4` (conversion extracted, clamp absent) | 0 | build-2-red.log |
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` (clamp absent) | **8** | test-2-red.log |
| `cmake --build build --target LinkPhaseLockTest -j4` (clamp applied) | 0 | build-3-green.log |
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` (clamp applied) | **0** | test-3-green.log |
| `cd build/tests && ./LinkPhaseLockTest` (clamp applied, per-test lines) | **0** | test-4-green-direct.log |
| `cmake --build build --target zene LinkPhaseLockTest AbletonLinkSessionTest AbletonLinkInteropTest AbletonLinkAllocatorTest AbletonLinkWorkDispatcherTest AbletonLinkEsp32RunnerTest LinkAudioCodecTest LinkAudioStreamTest ControlLinkCommandsTest -j4` | 0 | build-4-family.log |
| `cd build/tests && ctest -R '^(LinkPhaseLockTest\|AbletonLinkSessionTest\|…\|ControlLinkCommandsTest)$' --output-on-failure` | 8 (8 of 9 pass; `AbletonLinkSessionTest` SEGFAULTS, see Other findings) | test-5-family.log |
| `diff -u --label a/src/core/LinkPhaseLock.cpp --label b/src/core/LinkPhaseLock.cpp logs/linkphase-buggy.cpp logs/linkphase-fixed.cpp > logs/fix.patch` | 1 (diff's "differences found", expected) | fix.patch |
| `git apply logs/fix.patch` (buggy → fixed) | 0 | - |
| `git apply -R logs/fix.patch` (fixed → buggy: the fix reverted) | 0 | - |
| `cmake --build build --target LinkPhaseLockTest -j4` (fix reverted) | 0 | build-5-red-clamp-reverted.log |
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` (fix reverted) | **8** | test-6-red-clamp-reverted.log |
| `cd build/tests && ctest -R '^AbletonLinkSessionTest$' --output-on-failure` (fix reverted; is the segfault mine?) | 8 (same SEGFAULT, pre-existing) | test-7-red-abletonlinksession.log |
| `git apply logs/fix.patch` (fix restored) | 0 | - |
| `cmake --build build --target LinkPhaseLockTest -j4` (fix restored) | 0 | build-6-green-clamp-restored.log |
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` (fix restored) | **0** | test-8-green-clamp-restored.log |
| `cd build/tests && ./LinkPhaseLockTest` (fix restored, per-test lines) | **0** | test-9-green-direct-repeat.log |
| `cd build/tests && ./LinkPhaseLockTest` ×3 (determinism) | 0, 0, 0 | test-10-repeat-1..3.log |
| `cmake --build build --target zene -j4` (header changed: rebuild the product) | 0 | build-7-zene-final.log |
| `cd build/tests && ctest -R '^(LinkPhaseLockTest\|AbletonLinkInteropTest\|…\|ControlLinkCommandsTest)$' --output-on-failure` (final state, 8 tests) | **0** | test-11-family-final.log |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** (could not run: see Gates) | gates-1.log |

The RED run (`test-2-red.log`, and `test-6-red-clamp-reverted.log` after the explicit revert) prints:

```
FAIL!  : LinkPhaseLockTest::aReLockPastTheLastTickStaysOnTheTimeline() 'head.ticks >= 0' returned FALSE.
(beat 4.47392e+07 wrapped the play head to tick -2147483648)
Totals: 12 passed, 1 failed, 0 skipped, 0 blacklisted, 649ms
0% tests passed, 1 tests failed out of 1
```

The GREEN runs (`test-4-green-direct.log`, `test-9-green-direct-repeat.log`) print:

```
PASS   : LinkPhaseLockTest::aReLockPastTheLastTickStaysOnTheTimeline()
PASS   : LinkPhaseLockTest::reLockPositionsInsideTheTickRangeAreUnchanged()
QINFO  : LinkPhaseLockTest::theFollowerPeriodDoesNotAllocate() allocations=0 over 64 periods; periods 64, holds 0, jumps 1
Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 629ms
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → **EXIT 1**, and it
printed no PASS/FAIL table at all. It died before the table, computing the base listings:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). Stage explicit paths and commit on your own branch only.
Traceback …
subprocess.CalledProcessError: Command '['git', '-C', '…/gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568…']' returned non-zero exit status 97.
```

(`feature_check.py:58-60`; the cache file `gate-baselines/23cd3568….json` for this base does not exist, and
the checkout that would create it is refused by the lane guard. I did not work around the guard. Same
refusal as the earlier lanes `docs/qwen-fixes-2026-10/cluster-2951.md` and `cluster-4056.md`.)

So the same eight rows were run directly, from the worktree, with their own exit codes:

| Row | Command | Exit | Log |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | gate-fork-sources.log |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | gate-all-sources-reproduce.log |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` (3494 changed paths declared) | 0 | gate-no-upstream-regression.log |
| check-namespace | `tests/scripted/check-namespace` (0 errors) | 0 | gate-check-namespace.log |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | gate-no-tautology.log |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | gate-doc-figures.log |
| complexity | `PYTHONPATH=<logs>/pylib bash tests/complexity-gate.sh --check` | 0 (`PASS (check mode: no regressions; baseline not written)`, 0 REGRESSION lines, no item in my files) | gate-complexity-2.log |
| file-length | `bash tests/file-length-gate.sh --check` | 0 (`PASS`, 0 REGRESSION lines, no item in my files) | gate-file-length.log |

The complexity gate needs `lizard`, which this image lacks (`complexity-gate: lizard is not installed`,
exit 2, `gate-complexity.log`); `pip install --user lizard` is refused by PEP 668, so it was installed into
the log folder (`pip install --target <logs>/pylib lizard`, EXIT 0, `pip-lizard-target.log`) and only
`PYTHONPATH` was pointed at it. No gate file, limit or baseline was modified. My new function is
straight-line code (no branch, CCN 1 ≤ 10) and no new file was added, so neither ratchet lists any file
of mine — the table row `feature_check` would print for them is "no new item in your files".

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  with `git apply -R logs/fix.patch` (EXIT 0, the file then byte-equal to `logs/linkphase-buggy.cpp`),
  rebuilt (`build-5-red-clamp-reverted.log`, EXIT 0), `ctest -R '^LinkPhaseLockTest$'` → **EXIT 8**
  (`test-6-red-clamp-reverted.log`: `wrapped the play head to tick -2147483648`). Restored with
  `git apply logs/fix.patch` (EXIT 0, byte-equal to `logs/linkphase-fixed.cpp`), rebuilt
  (`build-6-green-clamp-restored.log`, EXIT 0), the same `ctest` → **EXIT 0**, 13 passed
  (`test-8-green-clamp-restored.log`). Earlier the same pair of runs was made against the first green
  build (`build-2-red.log` / `test-2-red.log`, `build-3-green.log` / `test-3-green.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It calls
  `link::playHeadForBeat(beats, framesPerTick)` with injected arguments; there is no clock, thread, engine,
  session or sleep in it, and no dependence on a Link session's phase. The three repeat runs
  (`test-10-repeat-1..3.log`) all exit 0.
- **The fix is at the cause and complete.** The unchecked cast was the only beat-to-tick conversion on the
  Link path and it is now the one clamped conversion (`src/core/LinkPhaseLock.cpp:126-137`); the single
  caller (`src/core/LinkAudioFollower.cpp:86-91`) and the single producer of its input
  (`PhaseLock::relock`, `src/core/LinkPhaseLock.cpp:104-117`) were checked, and no other `setTicks` call
  exists in the Link code. The lower bound that was already there (`std::max(0.0, beats)`) is kept.
- **No collateral damage.** No file format, project, model or save/load code is touched, so old projects
  load and render exactly as before. The new limit is an upper clamp on a value that had no valid
  representation above it: every in-range re-lock target is bit-identical
  (`reLockPositionsInsideTheTickRangeAreUnchanged`), the nudge path is unchanged, and the local-start path
  (`requestBeat`, bounded by the timeline's own ticks) does not go through it. No command, undo step or
  control-surface entry was added, so the `ControlCommandsSnapshot` canary does not move.
- **Realtime.** The new code is `std::clamp`, `std::max`, `std::floor` and a two-field struct return: no
  allocation, free, lock, wait, log or allocating Qt call on the audio thread;
  `theFollowerPeriodDoesNotAllocate` still reports `allocations=0 over 64 periods`.
- **Undo and commands.** Nothing new is recorded and no command was added; a re-lock Jump already called
  `Timeline::setTicks` (which emits `positionJumped`) before this change, and does so unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE evidence** — not claimed; the verdict is FIXED (RED run above).
- **`submit_check.py`'s FAIL `gates (feature_check.py)`.** That script cannot run in this lane for a reason
  outside the change: `feature_check.py:58-60` runs
  `git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568…` to compute the ratchet baselines, the
  lane guard refuses it (`bunny-guard: … not allowed in a Bunny lane`, exit 97), and the cache it would
  otherwise read (`gate-baselines/23cd3568d9a36b46186ada831ed4f536e29749f2.json`) does not exist. The
  eight rows were therefore run directly and all eight exit 0 (table above); I did not work around the
  guard, edit a gate, a limit or a baseline.
- **Siblings of the command surface.** No file matching `ControlCommands*`, `ControlRegistry*`,
  `ControlReversibilityTable*` or `*Undo*` is changed by this cluster, so no sibling command is affected.
  The play head under Link is runtime state: the fix adds no command and changes no argument schema.
- **GUI.** No file under `src/gui` is changed, so no GUI harness run or screenshot is due.
- **State-sequence.** No file matching `src/core/Song*`, `src/core/*Record*`, `src/core/*Undo*`,
  `src/core/*Transport*`, `src/core/Take*` or `src/core/AudioEngine*` is changed, so no state-sequence
  artifact is due.

## Other findings

- `AbletonLinkSessionTest` SEGFAULTS in this environment (`test-5-family.log`): its
  `twoParticipantsFormOneSession` SKIPS because this host delivers no multicast datagram on
  `224.76.78.75:20808`, and the test then calls `AbletonLinkSession::numPeers()` on a null session
  (`Received signal 11 … in lmms::AbletonLinkSession::numPeers()`). It is not caused by this change: the
  same SEGFAULT occurs with the fix reverted (`test-7-red-abletonlinksession.log`), the test does not
  include any file this cluster changes, and the sibling cluster `new-p9-220` recorded the same failure.
  Not fixed here (out of scope, and it is a test-side null use plus a host networking limitation).
- The engine's own advance of the play head can itself leave the tick range at the very top of the
  timeline (`Timeline::setTicks` does not clamp and `Song::processNextBuffer` advances frames per period);
  that is a separate, pre-existing engine-wide matter, not the Link path, and is not changed here.
- `tests/complexity-gate.sh` needs `lizard`, which this image does not install and PEP 668 blocks from
  `--user`; it was installed into the log folder for the run only.
