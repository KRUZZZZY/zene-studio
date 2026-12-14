FIXED

# cluster new-p8-268: ripple movement can overflow signed tick arithmetic

new-p8-268: FIXED

## Verdict: REAL

The finding's line moved; on this branch's base (`3436a808b`) the arithmetic was at
`src/core/ArrangementEdits.cpp:261`, in `rippleShift` (`:251`):

```cpp
const tick_t start = clip->startPosition().getTicks();
if (clip == keep || start < from) { continue; }
clip->movePosition(TimePos(std::max<tick_t>(0, start + delta)));
```

`tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), so `start + delta` is a 32-bit signed add with no guard:
a sum past `INT_MAX` is undefined behaviour, and what the machine produces is a wrong position. The same
expression, character for character, was in the sibling helper `shiftClipsFrom` (`:139`, use at `:146`) -
the shift `range.delete`/`rippleAfterDelete`/`deleteRange` use to close a gap.

The behaviour is observable without UndefinedBehaviorSanitizer, because the existing clamp converts the wrap
into a wrong-but-defined position: `3 + (INT_MAX - 1)` wraps to `-2147483647`, and `std::max<tick_t>(0, ...)`
then puts the clip at tick 0. The RED runs below show exactly that (`oneTick->startPosition().getTicks()`:
actual 0, expected 2147483646), so this is not a sanitizer-only defect: a clip that the user ripples far to the
right jumps back to the start of the song.

Why the clamp must respect the clip's length (the wider type the value flows into): `Clip::endPosition()` is
`const int sp = m_startPosition; return sp + m_length;` (`include/Clip.h:131-135`), and `Track::length()` sums
`clip->endPosition()` for every clip (`src/core/Track.cpp:1335`), while `Clip::movePosition` calls
`Song::updateLength()` (`src/core/Clip.cpp:292`). Clamping the start at `INT_MAX` alone would therefore create a
fresh overflow the moment the clip has any length, so the fix clamps to `INT_MAX - length`.

## Fix (at the cause: one range-guarded helper, both shift sites)

`src/core/ArrangementEdits.cpp`:

- `clampedTick` (`:146`) brings a 64-bit tick back into what a clip position can hold: never before 0, never past
  `std::numeric_limits<tick_t>::max()`.
- `shiftedStart` (`:154`) takes the sum of `start` and `delta` in `std::int64_t` and clamps it to
  `[0, INT_MAX - max(0, length)]` - the highest start whose own end is still representable.
- `shiftClipsFrom` (`:170`) and `rippleShift` (`:285`) call it instead of `std::max<tick_t>(0, start + delta)`.

Behaviour for every sum that fits is bit-identical to before: `CLAMP(start + delta, 0, INT_MAX - length)` equals
`std::max(0, start + delta)` whenever `start + delta <= INT_MAX - length`, and for a clip whose end is
representable (`start + length <= INT_MAX`, i.e. every clip the model can hold) that is every in-range shift.
Nothing new allocates, locks, waits or logs; the helpers are pure arithmetic, called from the arranger's edit
paths, and `Clip::movePosition` already takes the change-in-model guard.

Scope check of the ripple family (`git show HEAD:src/core/ArrangementEdits.cpp`):
- `rippleShift` (`:251`) and `shiftClipsFrom` (`:139`) - the two places that construct a shifted clip position -
  are both fixed; there is no third.
- `rippleAfterMove` (`:269`) and `rippleAfterDelete` (`:337`) pass a *boundary*, not a position:
  `oldStart + moved->length().getTicks()` is the pre-move clip's own end and `start + length` is the deleted
  range's end. Both are `endPosition()` of a clip the model holds, so they are representable by construction
  (`include/Clip.h:131-135`); a project that overflows them already holds a clip whose end wrapped, which no
  arithmetic in this file can create now that the shifted positions are clamped. No guard added there.
- Caller `ControlCommandsClipArrange.cpp:76` (`clip.repeat`) passes `count * length`; `count` is capped at
  `MaxRepeats = 64` and `length` by the command schema, and any resulting overshoot is now clamped by
  `rippleShift` rather than wrapping.

## Regression test

`tests/src/core/ArrangementModesTest.cpp` (existing suite for this area, `ArrangementModesTest`, 18 cases before,
20 after):

- `aRippleShiftPastTheTopOfTheTickRangeStopsThere` - `rippleShift(m_track, 1, top - 1, moved)` over a one-tick
  clip at 3 and a two-tick clip at 192: both stop where their end still fits (`top - 1` and `top - 2`), the kept
  clip stays at 1, `endPosition()` is exactly `top`. Also covers `delta == 0` (nothing moves) and the mode-off
  reconfiguration (the shift does not run at all, so the clamp is not what holds the clips still).
- `aTrackWideShiftPastTheTopOfTheTickRangeStopsThere` - the sibling `shiftClipsFrom(m_track, 0, top - 1)` clamps
  the same way, and an in-range `-2` shift still lands exactly on `start + delta`.

Test matrix:

| path | how it is covered |
| --- | --- |
| normal path | in-range shift is exactly `start + delta` - second half of the track-wide test; existing `deleteClosesTheGapInARippleModeAsOneStep` stays green |
| failure path (the bug) | sum past the top of `tick_t` - first half of both new tests (RED below) |
| exhaustion | `length` at the top of the range leaves no room: the clamp ceiling is `INT_MAX - length`, i.e. 0; the start can never exceed what its end allows |
| reconfiguration | `ripple` off -> `rippleTracks()` is empty and nothing moves (own assertion); `ripple` track -> the shift runs (the rest of the test); `delta == 0` -> early return, asserted |
| audio thread | no new code on the audio path: the helpers are called from the arranger's edit helpers (GUI/command thread), do no allocation, lock, wait, log or signal; `Clip::movePosition` keeps its existing change-in-model guard |
| supported platform | `std::int64_t` / `std::clamp` / `std::numeric_limits` only, `<limits>` added to the file's includes; no Qt API, no platform header, so Qt 5.15, Qt 6, MSVC and macOS behave the same |

Undo is untouched: the fix changes where a ripple puts a clip, not how many checkpoints are taken
(`checkpointRipple` is not touched), so a rippled move stays one undo step.

## Commands and exit codes (log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-268.r1/logs`)

RED, before the product change (`build-1-red.log`, `test-2-red.log`):

```
cmake --build build --target ArrangementModesTest -j4        > build-1-red.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R "^ArrangementModesTest$" --output-on-failure > test-2-red.log 2>&1; echo EXIT=$?  -> EXIT=8
    FAIL! aRippleShiftPastTheTopOfTheTickRangeStopsThere  (actual 0, expected 2147483646)
    FAIL! aTrackWideShiftPastTheTopOfTheTickRangeStopsThere (actual 0, expected 2147483645)
    Totals: 18 passed, 2 failed
```

GREEN after the fix (`build-12-final-green.log`, `test-13-final-green.log` - the test file as committed):

```
cmake --build build --target zene ArrangementModesTest -j4   > build-16-final-green2.log 2>&1; echo BUILD_EXIT=$? -> BUILD_EXIT=0
cd build/tests && ctest -R "^(ArrangementModesTest|ClipJoinRippleTest|ArrangeToolsTest)$" --output-on-failure \
    > test-17-final-green2.log 2>&1; echo TEST_EXIT=$?                                                     -> TEST_EXIT=0
    1/3 ArrangementModesTest Passed -- 2/3 ArrangeToolsTest Passed -- 3/3 ClipJoinRippleTest Passed
```
(`test-13-final-green.log`: `ArrangementModesTest` alone, `TEST_EXIT=0`; `build-12-final-green.log`:
`BUILD_EXIT=0`. `test-4-green.log` is an earlier run of the same family where the two sibling binaries were
`Not Run` because they had not been built yet; `build-5-siblings.log` `EXIT=0` built them, and `test-6-green.log`
then showed 3/3 passing - superseded by `test-17`.)

Step 4b - the test catches the bug (`fix.patch` holds the product diff only):

```
git diff -- src/core/ArrangementEdits.cpp > logs/fix.patch                 -> DIFF_EXIT=0
git apply -R logs/fix.patch                                               -> REVERSE_APPLY_EXIT=0
cmake --build build --target ArrangementModesTest -j4 > build-14-final-red.log 2>&1   -> BUILD_EXIT=0
cd build/tests && ctest -R "^ArrangementModesTest$" --output-on-failure \
    > test-15-final-red.log 2>&1                                         -> TEST_EXIT=8
    FAIL! aRippleShiftPastTheTopOfTheTickRangeStopsThere  (actual 0, expected 2147483646)
    FAIL! aTrackWideShiftPastTheTopOfTheTickRangeStopsThere (actual 0, expected 2147483645)
git apply logs/fix.patch                                                  -> REAPPLY_EXIT=0
cmake --build build --target zene ArrangementModesTest -j4 > build-16-final-green2.log 2>&1 -> BUILD_EXIT=0
cd build/tests && ctest -R "^(ArrangementModesTest|ClipJoinRippleTest|ArrangeToolsTest)$" \
    > test-17-final-green2.log 2>&1                                      -> TEST_EXIT=0
```

Gates (`gates-11.log`), unpiped:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-11.log 2>&1
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology /
       doc-figures / complexity (no new item in your files) / file-length (no new item in your files)
  RESULT: PASS                                    -> GATES_EXIT=0
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` (`REVERSE_APPLY_EXIT=0`) -> build `BUILD_EXIT=0` (`build-14-final-red.log`) ->
  `ctest` `TEST_EXIT=8` (`test-15-final-red.log`, the two new cases fail with actual 0). Restored:
  `git apply logs/fix.patch` (`REAPPLY_EXIT=0`) -> build `BUILD_EXIT=0` (`build-16-final-green2.log`) ->
  `ctest` `TEST_EXIT=0` (`test-17-final-green2.log`, 3/3).
- **The test is deterministic.** No wall clock, sleeps, threads or timers: it builds clips at fixed ticks
  (`clipAt(m_track, 3, 1)`, `clipAt(m_track, Bar, 2)`), injects the shift distance as a literal
  (`std::numeric_limits<tick_t>::max() - 1`) and calls `arrangement::rippleShift` / `arrangement::shiftClipsFrom`
  directly; the mode is set through the real `arrangement.modes` command and reset by the suite's `cleanup()`.
- **The fix is at the cause and complete.** One helper, both position-shifting sites: `rippleShift`
  (`src/core/ArrangementEdits.cpp:285`) and its sibling `shiftClipsFrom` (`:170`). Callers checked:
  `ControlCommandsClipArrange.cpp:76` (`clip.repeat`), `ArrangementEdits.cpp` `rippleAfterMove` (`:297`) and
  `rippleAfterDelete` (`:340`) pass boundaries that are a clip's or a range's end, representable by construction
  (see the scope check above), so they need no guard; `deleteRange` (`:176`) reaches the fixed helper through
  `shiftClipsFrom`. The wider value (`endPosition()`, `Track::length()`) is why the ceiling is `INT_MAX - length`.
- **No collateral damage.** Old projects load unchanged: nothing in load/save was touched, and the clamp only
  differs from the old expression when the sum would have overflowed. Any caller that legitimately shifts inside
  the range gets exactly `start + delta` (asserted for `-2`). A clip whose end is representable is never rejected;
  only a position whose end would not fit is pulled back to the last one that does. `zene` itself was rebuilt
  (`build-16-final-green2.log`, `BUILD_EXIT=0`) and the three neighbouring suites pass (`test-17`, `TEST_EXIT=0`).
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE** - the base code performed the unguarded sum
  (`git show HEAD:src/core/ArrangementEdits.cpp` lines 146 and 261), and the RED runs above show the wrong
  position it produced.

## Other findings

- The same unguarded `clip->startPosition().getTicks() + delta` shape exists outside this finding's file, e.g.
  `ControlCommandsArrangeTools.cpp:252` (`moveClips`, used by the folder-move command, whose schema bounds
  `delta` but not the resulting position) and `moveFollowingAutomation`
  (`ArrangementEdits.cpp:328-330`, `origin` / `oldStart + length - 1 - origin`). They are the same class of
  defect but a different command family; not changed here, because this job fixes one bug and moving them would
  change behaviour far outside it.
