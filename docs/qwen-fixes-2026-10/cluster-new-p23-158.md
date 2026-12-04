FIXED

# Cluster new-p23-158 — a forward seek past a looped MIDI clip's end counted a loop pass

Round 2. This report replaces the round-1 `FALSE-POSITIVE` one, and the send-back is accepted: the underflow
half of the finding is not real, the **forward-seek** half is, and it is now fixed at its cause.

## Verdict and reasoning

The finding claimed two things.

**Claim 2 — "a forward seek crossing a wrap boundary counts a pass" — REAL, in `Song`, now fixed.**
`Song::loopWraps()` is the wrap count the pass is made from, and the documented contract is "not a seek, which
moves the position too" (`include/Song.h:386-390`). In `PlayMode::MidiClip` with a clip that plays its own
loop, that contract was violated:

- the piano roll's play button starts the clip with its own loop — `src/gui/editors/PianoRoll.cpp:4388`
  calls `Song::playMidiClip(m_midiClip)`, whose `loop` argument defaults to `true` (`include/Song.h:708`), and
  that sets `m_loopMidiClip = true` (`src/core/Song.cpp:1176-1177`);
- the clip's loop was enforced **only inside the tick loop, with `wrapping = true`**
  (`src/core/Song.cpp:617-620`; before this change `:608-611`). `Song::enforceLoop` counts a wrap whenever
  the position is at or past the loop end and `wrapping` is true (`src/core/Song.cpp:711-720`, the count at
  `:717`) — it cannot tell a position that *played* there from one a **seek** put there;
- a piano-roll marker drag seeks exactly that timeline: `src/gui/editors/TimeLineWidget.cpp:523-524`
  (`m_timeline->setTicks(...)`), and that widget is bound to `Song::getTimeline(PlayMode::MidiClip)` at
  `src/gui/editors/PianoRoll.cpp:291-292`;
- so a forward seek at or past the clip's end bumped `Song::loopWraps()` on the next tick boundary.
  `MidiPlayback::tickPlayed` turns that counter into the pass (`src/core/MidiPlayback.cpp:85-86`), which is
  what a note's recurrence reads, and `MidiTakeCapture::publishPosition` stamps the same counter
  (`src/core/Song.cpp:523`). A recurrence "on every 2nd pass" therefore skipped a pass on a seek.

The fix is nine lines at `src/core/Song.cpp:571-579`: the clip's own loop now gets the same correction before
the period that the timeline's own loop already got (`src/core/Song.cpp:568-570`). A position at or past the
clip's end when a period starts is a seek's or a start's, so it is put back with `wrapping = false` and counts
nothing; the tick-loop call keeps `wrapping = true` (`src/core/Song.cpp:617-620`), so a tick that *plays* on to
the clip's end is still counted, exactly once. The correction costs one comparison per period while the
position is inside the loop, and the call it makes on a seek is the same `enforceLoop`/`setTicks` the timeline
loop's correction already makes on this same thread: nothing allocates, frees, locks, waits, logs or emits a
new signal on the render path. No undo step and no control command is involved.

**Claim 1 — "a backward seek makes `loopWraps < m_lastWraps`, so the unsigned subtraction underflows" — NOT
REAL.** A seek does not move the counter: the only product writer is the increment at `src/core/Song.cpp:717`
(inside `enforceLoop`, and only when `wrapping && playedToEnd`), the atomic is private
(`include/Song.h:745,868`), the only other writer is the test seam (`include/Song.h:392`), and
`Song::setPlayPos` only sets the timeline tick (`include/Song.h:372-379`). `MidiPlayback::m_lastWraps` takes
that same counter (`src/core/MidiPlayback.cpp:80,87`), so at the subtraction (`:85`) `loopWraps >=
m_lastWraps` always holds. The guard the finding proposes would be dead code, and it would not have fixed
claim 2 either, because there the counter genuinely rose.

## State sequence

The manifest carries a `state-sequence` for
`NotePlaybackTest::aSeekPastALoopedClipsEndIsNotAPass`. The states the test drives, in order
(`tests/src/core/NotePlaybackTestParts1.h:405-453`):

1. **S0 — clip loop playing, pass 0**: `playMidiClip(m_clip, true)` after `MidiPlayback::stopped()`; one
   period rendered; asserted `loopWraps() == before` and `pass() == 0` (`:426-433`).
2. **S1 — a forward seek past the clip's end**: `setPlayPos(clipEnd + 24, PlayMode::MidiClip)`, the
   piano-roll marker drag (`:434-437`).
3. **S2 — corrected with no wrap**: after the next tick boundary the position is back inside the clip,
   `loopWraps() == before` and `pass() == 0` (`:438-445`). This is the state that used to read
   `loopWraps() == before + 1`.
4. **S3 — a genuine wrap**: playing on to the clip's end gives `loopWraps() == before + 1` and `pass() == 1`
   (`:446-452`).

## Regression test

`tests/src/core/NotePlaybackTestParts1.h:405-453` `aSeekPastALoopedClipsEndIsNotAPass`, declared at
`tests/src/core/NotePlaybackTest.cpp:470-472`. It drives the product path (`Song::playMidiClip`, then
`Song::setPlayPos` on the MidiClip timeline), asserts the seek counts no wrap and no pass, and then asserts a
genuine wrap still counts exactly one pass, so the fix cannot pass by suppressing loop wrapping altogether. No
wall clock, no sleep, no thread: every wait is a bounded `renderNextPeriod()` loop that stops on a counter, and
the pass values are the ones the render produced. A `RestoreTransport` guard (`:415-426`) stops the transport
and leaves the clip loop off on every return path.

## Commands run and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-158`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-158.r2/logs/`. Builds use `-j4`; ctest runs from
`build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build the test before the fix (compile error in the new test) | `cmake --build build --target NotePlaybackTest -j4` | 2 | `build-1.log` |
| build the test before the fix | `cmake --build build --target NotePlaybackTest -j4` | 0 | `build-2.log` |
| **RED before any fix** | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 8 | `test-red-2.log` — `aSeekPastALoopedClipsEndIsNotAPass`: `Actual (song->loopWraps()): 2`, `Expected (before): 1` |
| build with the fix | `cmake --build build --target NotePlaybackTest -j4` | 0 | `build-3.log` |
| **GREEN with the fix** | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 0 | `test-green-1.log` (1/1 passed) |
| per-function results | `ctest -R '^NotePlaybackTest$' -V --output-on-failure` | 0 | `test-green-1-verbose.log` — PASS for `aSeekPastALoopedClipsEndIsNotAPass`, `aLoopWrapIsAPassAndASeekBackIsNot`, `aLoopWrapCountPassesTheThirtyTwoBitLimit`, `aRecurrenceSkipsThePassesItIsNotOn` |

### 4b — the same test with the product change reversed

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| capture the product-only patch | `git diff -- src/core/Song.cpp > <logs>/fix.patch` | 0 | `fix.patch` (20 lines) |
| reverse it | `git apply -R <logs>/fix.patch` | 0 | — |
| rebuild reverted | `cmake --build build --target NotePlaybackTest -j4` | 0 | `build-4-reverted.log` |
| **RED on the reverted tree** | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 8 | `test-red-3-reverted.log` — same function, `Actual (song->loopWraps()): 2`, `Expected (before): 1` |
| restore it | `git apply <logs>/fix.patch` | 0 | — |
| rebuild restored | `cmake --build build --target NotePlaybackTest -j4` | 0 | `build-5-restored.log` |
| **GREEN restored** | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 0 | `test-green-2-restored.log` (1/1 passed) |

### Family and the application build

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| rebuild `zene` and the test | `cmake --build build --target zene NotePlaybackTest -j4` | 0 | `build-6-zene.log` |
| build the wrap/take/marker family | `cmake --build build --target NotePlaybackTest UnmuteChaseTest ProjectMarkersTest WarpMarkersTest MidiTakeRecordTest MidiTakeMenuTest -j4` | 0 | `build-7-family.log` |
| run that family | `ctest -R '^(NotePlaybackTest\|UnmuteChaseTest\|ProjectMarkersTest\|WarpMarkersTest\|MidiTakeRecordTest\|MidiTakeMenuTest)$' --output-on-failure` | 0 | `family-run-2.log` (6/6 passed) |

## Gates

`feature_check.py` still cannot print its table in this session, for the reason the package documents itself:
it computes the base commit's baseline by checking the base out into `gate-baselines/tree`, that directory is
read-only in the lane jail, there is no cached `23cd3568d9….json` for this base, and the bunny git guard
refuses `git checkout --detach` (`gates-1.log`, EXIT=1:
`bunny-guard: 'git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d…' is not allowed`, then
`CalledProcessError … exit status 97`). `warm_feature_baselines.py:5-9` names this exact limitation and fills
the cache from a timer outside the jail.

Every gate was therefore run directly (`gates-direct.log`, one log each):

| Gate | EXIT | Log |
| --- | --- | --- |
| fork-sources | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | 0 | `gate-no-upstream-regression.log` (the `src/core/Song.cpp` line is in `tests/upstream-modifications.txt`) |
| check-namespace | 0 | `gate-check-namespace.log` |
| no-tautology | 0 | `gate-no-tautology.log` |
| doc-figures | 0 | `gate-doc-figures.log` |
| complexity | 2 | `gate-complexity.log` — `lizard is not installed`, so it lists nothing |
| file-length | 0 | `gate-file-length.log` — `PASS (check mode: no regressions; baseline not written)` |

No gate script, limit or baseline was edited. The change adds no new file and no new function: `tickPlayed`
and `enforceLoop` are unchanged, and the added block is inside an existing function.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Proven in
   the 4b table: reversed patch → build 0, ctest **8**, same assertion (`Actual (song->loopWraps()): 2`,
   `Expected (before): 1`); restored → build 0, ctest **0**. The first RED run, before any fix existed, is
   `test-red-2.log` (also 8).
2. **The test is deterministic.** No wall clock, sleeps or threads: the fixture renders periods in bounded
   loops that exit on `song->loopWraps()` / `getPlayPos()` conditions (`NotePlaybackTestParts1.h:439,447`), the
   seek is an injected tick (`:436`), and nothing in the assertions comes from timing. The `RestoreTransport`
   destructor (`:415-426`) restores the transport on every return path.
3. **The fix is at the cause and complete.** The cause is `Song`'s clip-loop correction being reachable only
   with `wrapping = true`, and it is corrected where every other seek correction lives
   (`src/core/Song.cpp:568-579`). Callers and siblings checked: the sole caller of `tickPlayed` is
   `src/core/Song.cpp:660`; the sibling subtractor of the same counter is `src/core/MarkerActions.cpp:92`
   (unchanged and still correct, since the counter still only rises); the sibling `enforceLoop` callers keep
   their own `wrapping` arguments and their own bounds
   (`src/core/Song.cpp:613-615` pattern, `:617-620` clip, `:623-634` timeline loop). The pattern branch is
   examined under "Other findings".
4. **No collateral damage.** No saved format, model or project state changed: the fix moves only *when* the
   existing clip-loop correction runs, and only for a position outside the clip's loop at the start of a
   period. Old projects load and render as before (no new attribute, no new model, nothing serialised). A
   genuine wrap is still counted and still counts one pass, which the second half of the new test asserts.
   The family run above (markers, warp markers, MIDI takes, chase, note playback) is green.
5. **ALREADY-FIXED / FALSE-POSITIVE code references: not applicable to this verdict.** The verdict is FIXED.
   The half that is not real cites `src/core/Song.cpp:717` (sole product writer of the counter, an increment),
   `include/Song.h:745,868` (the member is private), `include/Song.h:392` (test-only writer) and
   `src/core/MidiPlayback.cpp:80,85,87`. On the audio thread the new code is one comparison and, on a seek,
   the already-present `enforceLoop` → `Timeline::setTicks` call the timeline-loop correction makes at
   `src/core/Song.cpp:570`: no allocation, free, mutex, wait, log, Qt allocating call or new signal. Realtime
   sanitizer was not run (it does not run on this box).
6. **The pre-submit check's gates row.** It is `gates (feature_check.py)`, and it fails only because the
   wrapper cannot compute its baseline in the jail (above); every gate it can run is EXIT=0 or unmeasurable
   (complexity, `lizard` missing). Nothing in the gate scripts, limits or baselines was touched.
7. **The round-1 review's other points.** "No product change was submitted" — this round submits one
   (`src/core/Song.cpp`, nine lines), with the reversed-tree run above. "The existing seek test exercises Song
   mode" — correct: `tests/src/core/NotePlaybackTestParts1.h:379-404` stays as the Song-mode case, and the new
   test covers the clip path. "The worktree is clean" — the commit is the last step and `git status` is empty
   after it.

## Other findings

- **The pattern loop has the same shape.** `src/core/Song.cpp:613-615` enforces a pattern's loop only in the
  tick loop with `wrapping = true`, and `src/gui/editors/PatternEditor.cpp:65-67` binds a `TimeLineWidget` to
  `Song::getTimeline(PlayMode::Pattern)`, whose marker drag calls `setTicks` (`TimeLineWidget.cpp:523-524`).
  So a forward seek past a pattern's end can count a wrap the same way. I did not change it here: the finding
  and the send-back name the clip path, no test in the tree plays a pattern through `processNextBuffer`, and a
  change there would need a pattern-playback fixture to be proof-carrying (DoD 2). Reported, not fixed; it is
  worth its own item.
- `feature_check.py`'s lazy baseline cannot run inside the lane jail for an uncached base (see Gates);
  `warm_feature_baselines.py` is the designated outside-the-jail filler. Left untouched.
- The complexity gate is unmeasurable on this box (`lizard is not installed`) and reports no listing, so it
  cannot flag anything here. Left untouched.


