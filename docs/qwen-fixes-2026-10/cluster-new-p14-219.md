FALSE-POSITIVE

new-p14-219: "An already matching phase is returned instead of the next one". Reported file
`src/3rdparty/ableton-link/link/include/ableton/link/Phase.h` (there is no `.h`; the header is `Phase.hpp`),
reported lines 60-63; the function `nextPhaseMatch` is `src/3rdparty/ableton-link/link/include/ableton/link/Phase.hpp:54-60`.

## Decision

The arithmetic the finding reports is real - I measured it - but the answer it calls correct is not the
contract of this product, and the change it proposes would alter three things that are not the bug. What is
actually inaccurate is one line of upstream's comment in a file the fork vendors byte for byte.

## What the code does (measured, not recalled)

The probe `logs/probe-phase.cpp` includes the vendored header verbatim; `logs/probe-1.log` is its output:

```
phase(0,4)=0.000000  phase(4,4)=0.000000  (already matching)
nextPhaseMatch(4,0,4)       = 4.000000  (finding: should be 8)
  advance-when-diff-is-zero = 8.000000
nextPhaseMatch(5,1,4)       = 5.000000  (already matching, same result)
nextPhaseMatch(6,1,4)       = 9.000000  (not matching: both semantics agree)
closestPhaseMatch(6,0,4)    = 4.000000  (tie: x-quantum/2 is an exact match)
  advance-when-diff-is-zero = 8.000000  (tie moves -2 -> +2 beats)
```

`Phase.hpp:58-59` returns 4 for the finding's own example (`x = 4`, `target = 0`, `quantum = 4`), exactly as
reported. The open question is only whether 8 would be the right answer, and in this tree it is not.

## Why 8 is not the right answer

### 1. The reported file is not this fork's code

`git hash-object src/3rdparty/ableton-link/link/include/ableton/link/Phase.hpp` prints
`8354297a25177207c3eb55e9f0c33ec6dd1c45b2`, which is the blob sha `src/3rdparty/ableton-link/MANIFEST.tsv:585`
records for `Ableton/link@9c9091275e707ab09d09a5a608fcdb84bf0dec85` (`include/ableton/link/Phase.hpp`). The
file is unmodified upstream text, registered as vendoring, not as fork code:
`tests/upstream-modifications.txt:2076` - "fork-ADDED vendoring (050/feat-link-interop, WF-051, owner decision
2026-10-07), not a change to inherited code". The same function is duplicated in the Carla hylia tree at
`plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/Phase.hpp:54-59`, so a "fix" would have to
change two vendored copies, and would falsify the MANIFEST provenance row for both.

### 2. The fork's own phase matcher states the opposite contract, and an existing test pins it

The scheduling the finding describes is Zene's own, not Link's arithmetic:

- `include/LinkPhaseLock.h:106`: "The first beat **at or after** `fromBeat` whose phase equals `beat`'s."
- `src/core/LinkPhaseLock.cpp:49-54` implements exactly that: `fromBeat + (ahead - period * floor(ahead / period))`,
  which is `fromBeat` itself when the phases already match.
- `tests/src/core/LinkPhaseLockTest.cpp:134` asserts the finding's case in the fork's function:
  `QCOMPARE(PhaseLock::nextPhaseMatch(5.0, 1.0, 4.0), 5.0)` - an already matching phase returns `fromBeat`,
  not the next match. `ctest -R LinkPhaseLock` ran it and passed (EXIT=0, `test-1.log`, 1/1 tests passed).

My probe measured the vendored function on the same input: `nextPhaseMatch(5,1,4) = 5`. The two agree today;
the finding asks for them to disagree.

### 3. Acting immediately on an exact hit is what the callers need, and waiting a quantum is measured harm

- In the vendored library the only caller of `nextPhaseMatch` is
  `src/3rdparty/ableton-link/link/include/ableton/Link.ipp:236-247` (`SessionState::requestBeatAtTime`), whose
  own doc says the request is executed "until the next time at which the session phase matches the phase of the
  event" (`src/3rdparty/ableton-link/link/include/ableton/Link.hpp:312-321`). When the phase matches now, that
  time is now. Zene relies on that: `src/core/AbletonLinkSession.cpp:109-114` sends the start through
  `setIsPlayingAndRequestBeatAtTime` with the comment "the play head's beat lands on `at`, so a start is
  immediate".
- In the fork's scheduler the exact-aligned case is the ordinary "start on the bar line" case, and the harm is
  measurable. `logs/probe-phaselock.cpp` drives the real `PhaseLock::step()` (`linkBeat = 8`, `zeneBeat = 0`,
  `quantum = 4`, a local start) and then repeats `arm()`'s three lines with the finding's rule;
  `logs/probe-2.log`:

```
aligned start: action=Nudge offset=-8.000000 target=0.000000 locked=1
same start, advance-when-zero rule: startBeat=12.000000 offset=-12.000000 target=-4.000000 -> Hold (count-in)
```

  Today the aligned start locks and plays at once (`src/core/LinkPhaseLock.cpp:64-95`: `arm()` puts the
offset at a whole number of quanta, then `step()` finds the target is not below the hold position and locks). With "advance by one
  quantum", `arm()` picks a start beat one quantum later, the target lands below the hold position, and the
  transport sits silent for a whole quantum - a bar at 4/4 - before playing, even though the play head was
  already on the session grid.

### 4. The change would move the shared grid arithmetic, not just the reported case

`Phase.hpp:65-68` (`closestPhaseMatch`) is `nextPhaseMatch(x - quantum/2, ...)`, so the zero-difference branch is
its exact-match tie: measured, `closestPhaseMatch(6,0,4)` is 4 today and would become 8, flipping the result from
`x - quantum/2` to `x + quantum/2`. That function feeds `toPhaseEncodedBeats` / `fromPhaseEncodedBeats`
(`Phase.hpp:76-99`), which `forceBeatAtTimeImpl` (`Link.ipp:250-262`) uses to shift the timeline every Link peer
agrees on. A one-quantum advance there is behaviour outside the reported case, in arithmetic shared over the wire.

## What is inaccurate, and why I did not "fix" it

`Phase.hpp:51` says "the least value **greater than** x", while `:58-59` yields the least value `>= x`. That is
upstream's comment, and upstream behaves this way in the version the fork pins. Correcting it means either
changing a provenance-locked vendored file (two copies) or filing it upstream; it is not a defect in Zene's
behaviour, and no test in this tree can fail on it. I reported it under Other findings instead of editing the
vendored tree.

## Commands run and exit codes

| Command | EXIT | Log |
| --- | --- | --- |
| `git hash-object src/3rdparty/ableton-link/link/include/ableton/link/Phase.hpp` | 0 (`8354297a...`) | quoted above |
| `g++ -std=c++20 -O0 -Wall -DLINK_PLATFORM_LINUX=1 -DASIO_STANDALONE=1 -I .../link/include -I .../asio/include logs/probe-phase.cpp -o logs/probe-phase` | 0 | `build-probe-5.log` |
| `logs/probe-phase > logs/probe-1.log` | 0 | `probe-1.log` |
| `g++ -std=c++20 -O0 -Wall -I include -I logs/probe-include logs/probe-phaselock.cpp src/core/LinkPhaseLock.cpp -o logs/probe-phaselock` | 0 | `build-probe-6.log` |
| `logs/probe-phaselock > logs/probe-2.log` | 0 | `probe-2.log` |
| `cmake --build build --target LinkPhaseLockTest -j4` | 0 | `build-1.log` |
| `cd build/tests && ctest -R LinkPhaseLock --output-on-failure` | 0 (1/1 passed) | `test-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the commit) | 0 (RESULT: PASS, 8 PASS rows, 0 changed files) | `gates-1.log` |
| `git add docs/qwen-fixes-2026-10/cluster-new-p14-219.md && git commit` | 0 (`2e70ec6d38`) | `git log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-219` | 0 (RESULT: PASS - submit, 5 PASS, 0 FAIL) | `submit-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (after the commit) | 0 (RESULT: PASS, 8 PASS rows, 1 changed file: this report) | `gates-2.log` |

`git status --porcelain` was empty after both runs, so the tree this evidence describes is the tree that was
submitted.

## Other findings

- `Phase.hpp:51-53` (upstream Ableton Link, both the `src/3rdparty` copy and Carla's) documents `nextPhaseMatch`
  as "the least value greater than x" while the implementation returns the least value `>= x`, and `:52-53`
  promises "if the given quantum is 0, x is returned", which the implementation does not do: with `quantum == 0`
  the expression `(desiredPhase - xPhase + quantum) % quantum` divides by zero. Neither case is reachable from
  Zene: `AbletonLinkSession`/`LinkAudioFollower` pass a positive quantum (`src/core/LinkPhaseLock.cpp:51`
  guards `period > 0.0` on the fork's side). Worth an upstream note, not a fork change.

## Self-check

The pre-submit check (`submit-1.log`) reports 5 PASS, 0 FAIL, RESULT: PASS - submit, and asks the five items
below; each is answered here.

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable: the verdict is FALSE-POSITIVE, no product code changed, so there is no fix to revert and a test
  that failed without a fix cannot exist. The branch's diff against its base (`34b5e30a2`) is this report only.
  What I ran instead, to show the behaviour the finding calls wrong is the behaviour the tree specifies:
  `ctest -R LinkPhaseLock` EXIT=0 (`test-1.log`), whose `phaseHelpers` asserts the finding's exact case at
  `tests/src/core/LinkPhaseLockTest.cpp:134`, and the two probes (`probe-1.log`, `probe-2.log`) above.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The existing test I cite
  (`LinkPhaseLockTest::phaseHelpers`) is pure arithmetic on constants: no clock, no sleeps, no threads.
  My probes take fixed inputs (`linkBeat 8`, `zeneBeat 0`, `quantum 4`) and read no clock either. The parts of
  `LinkPhaseLockTest` that do use threads (`AttachGate`) are not part of this verdict and were not touched.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no fix, so nothing to keep
  consistent. The inspection that showed no fix is due: callers of `link::nextPhaseMatch` - the only one in the
  tree is `Link.ipp:242` (found with the fff `nextPhaseMatch` search, which also lists
  `plugins/CarlaBase/.../Phase.hpp:54`, the duplicate vendored copy, and the fork's separate
  `PhaseLock::nextPhaseMatch`); siblings - `Phase.hpp:67` (`closestPhaseMatch`) and
  `src/core/LinkPhaseLock.cpp:49` (the fork's own, documented "at or after" at `include/LinkPhaseLock.h:106`).
  All four read consistently with the current behaviour.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** Nothing changed: no product file, no test, no command, no
  save-format or undo surface. The one file this commit adds is this report. Had I made the proposed change, the
  collateral would have been the opposite: `closestPhaseMatch`'s tie, the beat grid `forceBeatAtTimeImpl` shares
  with every peer, and a full quantum of count-in on an already-aligned start (measured above).
- **Verdict evidence (FALSE-POSITIVE).** The intended contract: `include/LinkPhaseLock.h:106` ("at or after"),
  implemented at `src/core/LinkPhaseLock.cpp:49-54` and pinned by
  `tests/src/core/LinkPhaseLockTest.cpp:134` (`QCOMPARE(PhaseLock::nextPhaseMatch(5.0, 1.0, 4.0), 5.0)`), together
  with the fork's use of the vendored path at `src/core/AbletonLinkSession.cpp:109-114` and the vendored caller's
  own doc at `src/3rdparty/ableton-link/link/include/ableton/Link.hpp:312-321`. The code: the reported header is
  upstream's unchanged bytes - `git hash-object` gives `8354297a...`, the sha at
  `src/3rdparty/ableton-link/MANIFEST.tsv:585`, registered as vendoring at
  `tests/upstream-modifications.txt:2076`. If a reviewer still wants the sentinel changed, it is an owner decision
  on the vendored tree (two copies plus the MANIFEST/provenance rows), not a bug fix; I did not take it.
