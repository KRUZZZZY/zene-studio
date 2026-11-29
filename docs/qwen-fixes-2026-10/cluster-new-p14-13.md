FIXED

Cluster new-p14-13 (Luna BUG 12): "Joining clips can choose the wrong earliest clip" (`src/core/ControlCommandsClipArrange.cpp`, base line 230).

## What was wrong

- `joinable()` sorted the clips by `startPosition` alone (base line 230, `std::sort<... startPosition() < ...>`), but the join positions every later clip's notes and controller points from `wideSongStart`, which is `startPosition + startTimeOffset` (`src/core/ControlCommandsClipArrange.cpp:309`, `:322`). The two disagree whenever a clip is slipped.
- Two consequences, both real:
  1. **The wrong clip survives.** The command's own contract is "the earliest keeps its id" (`src/core/ControlCommandsClipArrange.cpp:351`), and the notes are placed from the wide song start. With a slipped clip the position-earliest clip is not the content-earliest one, so the id that survives is the wrong clip's.
  2. **A legal join is refused.** When the position-earliest clip carries the later offset, every other delta is negative, and `joinedContentFits` refuses anything that lands below tick 0 (`fitsTick` is `tick >= 0`, `:105`). The user sees "a note or a controller point of a later clip would move past the largest tick; nothing was changed" for a join that has no overflow at all. This is what the RED run below shows.

## The fix

[src/core/ControlCommandsClipArrange.cpp:209-212](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-13/src/core/ControlCommandsClipArrange.cpp:209) — `wideSongStart` moves above `joinable` so the comparator can call it; one definition, no forward declaration.

[src/core/ControlCommandsClipArrange.cpp:237-240](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-13/src/core/ControlCommandsClipArrange.cpp:237):

```cpp
// The same origin the join gives the notes, so the clip whose content starts earliest keeps its id;
// stable, so clips that start on the very same song tick keep the order the caller named them in.
std::stable_sort(clips->begin(), clips->end(),
    [](const MidiClip* a, const MidiClip* b) { return wideSongStart(a) < wideSongStart(b); });
```

`stable_sort` rather than `sort` because two clips can start on the very same song tick: their note deltas are then 0 either way, so the order is only observable in which id survives, and keeping the caller's order makes that deterministic instead of leaving it to the sort's tie behaviour.

Callers checked: `joinable()` has one caller, `joinClips()` (`:300`), and `clip.join` is the only entry point that reaches it — the GUI's "Join Selected Clips" runs the same command (`src/gui/shell/ShellCommandMenus.cpp:177`), so it gets the fix. `wideSongEnd` and `joinedContentFits` already agree with `wideSongStart`; nothing else in the file sorts clips. No other file joins MIDI clips (`clip.consolidate` makes a new clip from sample clips and picks no survivor).

Not changed: the joined clip's length is still `wideEnd - first->startPosition()` (`:335`), the existing "spans to the last one's end" rule. It ignores the slip on any clip, before and after this change — see Other findings.

No allocation, lock, wait or log is added, and this is a control-command handler, not an audio-thread path (the sort was already there). No control command was added or renamed, so the snapshot canary does not move. Undo is untouched: still one `addUndoStep({track})` per join, and the new test asserts the single undo step.

## Regression tests

[tests/src/core/ClipJoinRippleTest.cpp](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-13/tests/src/core/ClipJoinRippleTest.cpp:136) — two new cases in the existing file for the area, plus a `notePositionAt` helper at `:66`. No sleeps, no wall clock, no threads: the clips are built in the test, their offsets are set with `Clip::setStartTimeOffset`, and the result is read back from the registry.

- `joiningPicksTheEarliestClipInSongTimeNotInPositionOrder` (`:136`): clip A at position 0 with offset 200 (content from song tick 200) and clip B at position 100 with offset 0 (content from tick 100), named in that order. B is the earliest in song time, so B must keep its id, A's note must land at clip tick 100, B's own note stays at 0, and one undo brings both clips back. **This is the RED test** — without the fix the join is refused.
- `joiningTwoClipsAtOnePositionPicksTheEarlierOffset` (`:160`): the reported case. Two clips at position 0, offsets 48 and 0, the slipped one named first. The offset-0 clip must keep its id and the slipped clip's note must land at clip tick 48. Without the fix the join is refused (the input order decided the tie).

## Test matrix

| path | test | without fix | with fix |
|---|---|---|---|
| normal join, no offsets | `joiningGluesTheNotesIntoTheFirstClip` | PASS | PASS |
| slipped clip earlier in song time than a later-position clip | `joiningPicksTheEarliestClipInSongTimeNotInPositionOrder` | FAIL (refused) | PASS |
| two clips at one position, different offsets | `joiningTwoClipsAtOnePositionPicksTheEarlierOffset` | FAIL (refused) | PASS |
| exhaustion: moved note / note end / controller point past the largest tick | `joiningRefusesANotePastTheLargestTick`, `joiningRefusesANoteEndPastTheLargestTick`, `joiningRefusesAControllerPointPastTheLargestTick` | PASS | PASS |
| non-zero origin arithmetic | `joiningFromANonZeroOriginKeepsEveryNoteAtItsSongPosition` | PASS | PASS |
| undo: one step restores both clips | asserted inside the new test | not reached | PASS |
| audio thread | not touched — command handler, no new allocation/lock/log | n/a | n/a |
| platform | `std::stable_sort` and `std::sort` are the same standard header; no Qt 6-only API, so the Qt 5 / MSVC jobs see the same code | n/a | n/a |

## Commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-13.r1/logs`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target ClipJoinRippleTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R ClipJoinRippleTest --output-on-failure` (RED, test written, fix not applied) | `test-1-red.log` | 8 (2 failed: the two new cases, "past the largest tick") |
| 3 | `cmake --build build --target ClipJoinRippleTest zene -j4` | `build-2.log` | 0 |
| 4 | `ctest -R ClipJoinRippleTest --output-on-failure` (first GREEN attempt) | `test-2-green.log` | 8 — the new tests then failed on my expected note ticks, which were `12` because I misread `Note(length, pos, key)`; `clipAt` puts the note at pos 0. Test corrected, not the product. |
| 5 | `cmake --build build --target ClipJoinRippleTest -j4` | `build-3.log` | 0 |
| 6 | `ctest -R ClipJoinRippleTest --output-on-failure` (GREEN) | `test-3-green.log` | 0 (1/1 passed) |
| 7 | `./ClipJoinRippleTest joiningPicksTheEarliestClipInSongTimeNotInPositionOrder joiningTwoClipsAtOnePositionPicksTheEarlierOffset` | `test-4-green-named.log` | 0 (both PASS by name) |
| 8 | `git diff -- src/core/ControlCommandsClipArrange.cpp > logs/fix.patch` | `step4b-exits.log` | 0 |
| 9 | `git apply -R logs/fix.patch` | `step4b-exits.log` | 0 |
| 10 | `git diff --stat` after the reverse apply: only `tests/src/core/ClipJoinRippleTest.cpp` left, 55 insertions | `step4b-exits.log` | 0 |
| 11 | `cmake --build build --target ClipJoinRippleTest -j4` | `build-4.log` | 0 |
| 12 | `ctest -R ClipJoinRippleTest --output-on-failure` (fix reverted) | `test-5-red-nofix.log` | 8 (the same two cases fail: "a note or a controller point of a later clip would move past the largest tick") |
| 13 | `git apply logs/fix.patch` | `step4b-exits.log` | 0 |
| 14 | `cmake --build build --target ClipJoinRippleTest -j4` | `build-5.log` | 0 |
| 15 | `ctest -R ClipJoinRippleTest --output-on-failure` (fix back) | `test-6-green-again.log` | 0 (1/1 passed) |
| 16 | `cmake --build build --target ClipLinkTest RangeEditsTest -j4` | `build-6.log` | 0 |
| 17 | `ctest -R "ClipLinkTest\|RangeEditsTest" --output-on-failure` — the sibling commands in the same file (`clip.time_scale`) | `test-7-siblings.log` | 0 (2/2 passed) |
| 18 | `ctest -R ClipJoinRippleTest --output-on-failure` (family) | `test-8-family.log` | 0 (1/1 passed) |
| 19 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (RESULT: PASS) |

`fix.patch` touches only `src/core/ControlCommandsClipArrange.cpp`; the test file was never in it, so steps 12 and 15 measure the product change alone.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-13` → `RESULT: PASS - submit`, `SUBMIT_EXIT=0` (`logs/submit-1.log`). The pre-submit check has no FAIL; the five ASK items:

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted: `git apply -R logs/fix.patch` (EXIT 0) → `cmake --build … ClipJoinRippleTest` (EXIT 0) → `ctest -R ClipJoinRippleTest` **EXIT 8**, both new cases fail with "a note or a controller point of a later clip would move past the largest tick; nothing was changed" (`test-5-red-nofix.log`, `step4b-exits.log` `STEP4_ctest_nofix_EXIT=8`). Restored: `git apply logs/fix.patch` (EXIT 0) → build (EXIT 0) → `ctest -R ClipJoinRippleTest` **EXIT 0**, 1/1 passed (`test-6-green-again.log`, `STEP7_ctest_fix_EXIT=0`). The pre-fix RED run with the test already in place is `test-1-red.log` (EXIT 8); the same file green is `test-3-green.log` (EXIT 0) and `test-4-green-named.log` (both cases PASS by name, EXIT 0). `fix.patch` contains `src/core/ControlCommandsClipArrange.cpp` only, so the test file was identical in the red and green runs.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** Nothing is timed and no thread is involved: the test builds two `MidiClip`s in the song (`InstrumentTrack::createClip`, `changeLength`), injects the values under test with `Clip::setStartTimeOffset(TimePos(200))`, `(TimePos(48))` and `(TimePos(0))`, calls the command synchronously (`ControlRegistry::instance()->invoke`, `ControlRegistry::setReady(true)` in `initTestCase`), and reads the surviving clip model back (`clipIdOf`, `notes()`, `length()`). The only ordering that could vary (two clips on the same song tick) is pinned by `std::stable_sort`, and both tests assert the resulting id and note ticks.
3. **The fix is at the cause and complete: every caller and sibling checked.** `joinable()` has exactly one caller, `joinClips()` (`src/core/ControlCommandsClipArrange.cpp:300`), and `clip.join` is the only registration of it (`:347-351`); the GUI "Join Selected Clips" item runs that same command (`src/gui/shell/ShellCommandMenus.cpp:177`), so the other path into the function inherits the fix. The siblings inside the join already use `wideSongStart` (`:309` origin, `:322` delta, `:262` in `joinedContentFits`) and now so does the sort (`:239-240`); `wideSongEnd` is a clip end, not an origin, and is unchanged. No other file joins MIDI clips (`clip.join` appears only in this file, its test and the GUI menu). `clip.consolidate` is the sample-clip sibling and picks no surviving clip, so it has no equivalent sort; left alone.
4. **No collateral damage.** No serialization, project-load or saved-data code is touched — the change is one comparator inside a command handler, so old projects load exactly as before. No limit or check was added or tightened: `fitsTick` and the preflight are untouched, and the join now reaches them with deltas that are ≥ 0 by construction instead of refusing. With no offsets every delta is what it was before, and the unchanged tests pass: the 17 pre-existing cases in `ClipJoinRippleTest` all pass in the green runs (`test-3-green.log`, `test-8-family.log`, EXIT 0; they were already PASS lines in `test-1-red.log`), and `ClipLinkTest` with `RangeEditsTest` covers the sibling `clip.time_scale` in the same file (`test-7-siblings.log`, EXIT 0). No new product file, so `tests/fork-sources.txt` needs no line; `src/core/ControlCommandsClipArrange.cpp` is already listed there and `tests/src/core/ClipJoinRippleTest.cpp` is already listed in `tests/upstream-modifications.txt`. No control command was added or renamed, so the snapshot canary is unchanged.
5. **Not ALREADY-FIXED or FALSE-POSITIVE:** the verdict is FIXED. The base file really did sort by `startPosition` alone while the join used `wideSongStart`; the contract it broke is the command's own description, "the earliest keeps its id" (`src/core/ControlCommandsClipArrange.cpp:351`). The repaired code is at `:239-240`.

## Other findings

- The joined clip's length still comes from `wideEnd - first->startPosition()` (`src/core/ControlCommandsClipArrange.cpp:335`), where `wideEnd` is the largest `startPosition + length`. A slip therefore never extends the joined clip, and a note that a slip pushes past the last clip's end can sit outside the joined clip's drawn length. That is unchanged by this cluster (it happens with any positive delta, slipped or not) and is outside the reported bug.
- Unrelated to this file, `include/Clip.h:448` computes `timelinePos - m_startPosition - m_startTimeOffset` in `int`; left alone.
