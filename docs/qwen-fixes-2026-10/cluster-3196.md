ALREADY-FIXED

# Cluster 3196: Delayed notes can use another note's articulation

Finding (Luna patrol, `src/tracks/InstrumentTrackNotes.cpp:158`, historical): program and controller changes were
clamped to the current period's last frame even when the note was delayed beyond that period, so a later note's
program change could land between a delayed note's program change and its note-on.

## Verdict: ALREADY-FIXED on this branch (by Q050-015, commit b4a8ab691a)

The code the finding describes was the old `InstrumentTrack::sendArticulation(int index, f_cnt_t offset)`, which
did `const f_cnt_t now = std::min(offset, Engine::audioEngine()->framesPerPeriod() - 1);` and sent the program
and controller at `now` from `triggerNote`, in the trigger period. Commit b4a8ab691a ("feat(notes): articulation
map editor, keyswitch before its note, notes follow moved entries (Q050-015)") removed it (`git show b4a8ab691a --
src/tracks/InstrumentTrackNotes.cpp`). `git merge-base --is-ancestor b4a8ab691a HEAD` gave EXIT=0, so the fix is
on this branch.

What the code does now:
- `src/tracks/InstrumentTrackNotes.cpp:276-279`: `triggerNote` no longer sends anything. It resolves the note's
  articulation into POD `ArticulationEvents`.
- `src/tracks/InstrumentTrackNotes.cpp:296`: the events are stored on the note's own play handle
  (`handle->setArticulation(articulationEvents)`, first hit only). Layers copy them too
  (`src/core/InstrumentLayers.cpp:481`).
- `src/core/NotePlayHandle.cpp:273-278`: a handle whose offset is past this period only counts its offset down
  and returns, so a delayed note sends nothing until the period it starts in.
- `src/core/NotePlayHandle.cpp:324-336`: in that period, `sendArticulationEvents` is called at the note's own
  `offset()` (no clamp). It is called right before the same handle's note-on, at the same offset and inside the
  same `play()` call. No other note's program or controller can land between them, so a delayed note always
  starts with its own articulation.
- `src/tracks/InstrumentTrackNotes.cpp:233-254`: `sendArticulationEvents` passes the given time and offset straight
  to `processOutEvent`. There is no `std::min` against the period any more.

Regression coverage that already exists: `tests/src/core/ArticulationPlaybackTest.cpp:394`
`aDelayedNoteBringsItsArticulationWithIt` sets an 80 ms track delay (several periods) and asserts two things.
First, nothing sounds before the delay period. Second, program 7, CC 11=90 and keyswitch 25 arrive at the same
frame offset as the note's note-on (lines 405-411). Under the old clamping code the program and CC went out in
the trigger period, periods before the note-on, so this test checks the exact defect. Line 378,
`anArticulationComesAtTheFrameOffsetOfItsNote`, covers the in-period (non-delayed) case.

## Commands and results

| Command | EXIT |
|---|---|
| `git merge-base --is-ancestor b4a8ab691a HEAD` | 0 |
| `cmake --build build --target zene ArticulationPlaybackTest -j4 > logs/build-1.log 2>&1` | 0 (log ends `Built target ArticulationPlaybackTest`) |
| `cd build/tests && ctest -R ArticulationPlaybackTest --output-on-failure > logs/test-1.log 2>&1` | 0 (`100% tests passed out of 1`) |
| `cd build/tests && ./ArticulationPlaybackTest aDelayedNoteBringsItsArticulationWithIt > logs/test-2.log 2>&1` | 0 (`PASS   : ArticulationPlaybackTest::aDelayedNoteBringsItsArticulationWithIt()`) |

| red probe: old clamped send put back (below), `cmake --build build --target zene ArticulationPlaybackTest -j4 > logs/build-2.log 2>&1` | 0 |
| red probe: `cd build/tests && ./ArticulationPlaybackTest aDelayedNoteBringsItsArticulationWithIt > logs/test-3.log 2>&1` | **1** (`FAIL! ... 'first >= delayPeriods - 1' returned FALSE. (something sounded in period 0, before the note's delay of ~13)`, `ArticulationPlaybackTest.cpp(406)`) |
| `git apply -R logs/redprobe.patch` (restores the branch code) | 0 |
| `cmake --build build --target zene ArticulationPlaybackTest -j4 > logs/build-3.log 2>&1` | 0 |
| `cd build/tests && ./ArticulationPlaybackTest aDelayedNoteBringsItsArticulationWithIt > logs/test-4.log 2>&1` | 0 (`Totals: 3 passed, 0 failed, 0 skipped`) |
| `cd build/tests && ctest -R ArticulationPlaybackTest --output-on-failure > logs/test-5.log 2>&1` | 0 (`100% tests passed out of 1`) |
| `python3 .../qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (every gate PASS, `RESULT: PASS`) |

`logs/` is `/home/kruzzzzy/.config/kads/zene/state/runs/3196.r1/logs`.

No product code was changed by this job. The red probe was a temporary, uncommitted edit
(`logs/redprobe.patch`). In `InstrumentTrack::triggerNote` it removed `handle->setArticulation(...)` and put back
the pre-Q050-015 behaviour: the program and CC are sent from `triggerNote` at
`std::min(offset, framesPerPeriod() - 1)`, and the keyswitch is left out, as the old code deferred it through its
own play handle. With that edit the existing test fails. Without it, on the branch code, the test passes. So the
test checks exactly the defect the finding describes. The probe was reverted with `git apply -R` (EXIT=0), and
`git status` then showed only this report as new.

## Self-check

- **Regression test fails with the fix reverted and passes with it:** the fix (Q050-015) is already on the
  branch, so "reverted" means the red probe above, which restores the old clamped send. Red:
  `./ArticulationPlaybackTest aDelayedNoteBringsItsArticulationWithIt` gave EXIT=1 (test-3.log, failing at
  `tests/src/core/ArticulationPlaybackTest.cpp:406`). Green on the branch code: EXIT=0 (test-4.log), and the
  whole ctest family `ctest -R ArticulationPlaybackTest` gave EXIT=0 (test-5.log).
- **Deterministic:** the test drives the engine one period at a time, synchronously, with
  `Engine::audioEngine()->renderNextPeriod()` (`firstSoundingPeriod`,
  `tests/src/core/ArticulationPlaybackTest.cpp:187-203`). The delay is an injected value (`setDelayMs(80)`,
  line 400), and the events are read from the test consumer instrument's log. There are no sleeps, no wall-clock
  waits and no threads in the assertion path.
- **Fix at the cause and complete:** the cause was the send in the trigger period with the clamped offset in
  `triggerNote`. Q050-015 removed it, so no articulation is sent from `triggerNote` any more
  (`src/tracks/InstrumentTrackNotes.cpp:276-279`). Every path that sends now goes through the note handle:
  `NotePlayHandle::play` (`src/core/NotePlayHandle.cpp:326-330`, the only product caller of
  `sendArticulationEvents`, found by fff search), keyswitch release (`src/core/NotePlayHandle.cpp:302,505`), and
  layer handles, which copy the articulation (`src/core/InstrumentLayers.cpp:481`). Program/CC sends driven by
  controller lanes (`playClipControllers`, `src/tracks/InstrumentTrackNotes.cpp:171-184`) are not part of a note's
  articulation and never had the clamp.
- **No collateral damage:** this job changed no product code and no saved-data format. The only committed file is
  this report. No limit or check was added. Gates: `feature_check.py` EXIT=0, every row PASS.
- **ALREADY-FIXED evidence:** `git merge-base --is-ancestor b4a8ab691a HEAD` gave EXIT=0. The old clamp
  (`std::min(offset, Engine::audioEngine()->framesPerPeriod() - 1)` in `sendArticulation`) is gone, as
  `git show b4a8ab691a -- src/tracks/InstrumentTrackNotes.cpp` shows. Today the articulation is sent at the note's
  own offset, in its start period, right before its own note-on (`src/core/NotePlayHandle.cpp:273-278` and
  `324-336`).

Delegation: Haiku did three runs, each a build of `zene` and `ArticulationPlaybackTest` followed by the tests:
the baseline (build-1, test-1, test-2), the red probe (build-2, test-3) and the green rerun (build-3, test-4,
test-5). I checked the log tails myself. I kept the diagnosis (the history of the code and the
current call path) because it took a few reads of code I already had open. No Sonnet or DeepSeek task was needed,
since nothing had to be written or changed.

## Other findings

None.
