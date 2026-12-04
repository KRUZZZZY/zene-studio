FIXED

# Cluster new-p17-10 (BUG 2): `mixer.adjust` overstated how many channels changed

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-10.r1/logs/` (every EXIT code below is copied
from a file there). Worktree: `kads-new-p17-10`, branch `bugs/qwen-new-p17-10`, base `8e48d6bd35`.

## Verdict: REAL, fixed

`mixer.adjust` wrote every named channel and then answered with the size of the list it was handed, not
with the number of channels it moved.

- Before this change, the reply was `src/core/ControlCommandsMixerTools.cpp:280`:
  `return ControlResult::success({{QStringLiteral("adjusted"), static_cast<int>(channels.size())}});`
- The write that precedes it (`:273-278` before) clamped each channel's own value:
  `volume.setValue(std::clamp(volume.value() * factor, min, max))` and
  `pan.setValue(std::clamp(pan.value() + panDelta, -1.f, 1.f))`. A fader already at `maxValue()` and a
  pan already at `1.f` therefore keep exactly their values, yet were still counted.
- The only change-detection in the handler was `adjustWouldChange()` (`:243-253` before), and it answered a
  single boolean for the whole list ("does *any* channel move"), so the per-channel answer never existed.
  That boolean still decides whether an undo step is recorded at all, which is why the no-op case reported
  0 correctly (`MixerToolsTest::aClampOnlyAdjustmentDoesNothing`) while the partial case did not.

Reproduced before the fix: the new `MixerAdjustGainTest::theCountNamesOnlyTheChannelsTheMoveChanged`
(a fader at its top and its pan at `1.f`, ganged upward with a channel that can still move) failed with
`Actual (...) : 2`, `Expected (1) : 1` (`logs/test-1.log`, EXIT=8). The same assertion failed again with
the product change reverted on its own (`logs/test-4.log`, EXIT=8).

## The fix (product file `src/core/ControlCommandsMixerTools.cpp`)

Line numbers after the change:

- `:242-249` - new file-local `void movedValues(const MixerChannel&, float factor, float panDelta,
  float* volume, float* pan)`: the fader and pan the move lands at, with the same `std::clamp` bounds and
  the same order of evaluation as the write had.
- `:251-259` - new file-local `bool movesChannel(const MixerChannel&, ...)`: true when the values
  `movedValues` gives differ from the ones the channel holds (the same exact-float comparison
  `adjustWouldChange` already used at `:250` before).
- `:261-269` - `adjustWouldChange` now loops over `movesChannel`; same name, same contract, same answer for
  "record a step or not".
- `:271-281` - new file-local `bool moveChannel(MixerChannel&, ...)`: computes the target values, writes
  both (exactly as before, including writing the same value back to a channel that does not move), and
  returns whether the channel ended somewhere else.
- `:301-307` - `adjust` counts those returns into `adjusted` and replies with it. The early return for
  `db == 0.0 && pan == 0.0` (`:294`) and the early return when nothing moves (`:297`) are untouched, so a
  no-op still records no undo step and still reports 0.

What does not change: the values written and their order, the single `addUndoStep` for the named channels
(`:298-300`, unchanged), `Engine::getSong()->setModified()`, the argument validation, the registration text
(`:567-570`) and the reversibility table entry (`src/core/ControlReversibilityTableDevices.cpp:287`). The
only behaviour that moves is the integer in the reply.

## Why the count is right at the cause

The count is derived from the same values the write stores, in the same function that stores them
(`moveChannel`), so the reply cannot drift from what was written again. `adjustWouldChange` and the count
now share one definition of "moved" (`movesChannel`), where before there were two different ideas in the
same function.

## Callers and siblings checked

- One registration (`src/core/ControlCommandsMixerTools.cpp:567`) and one handler; nothing else in the
  tree calls `adjust` directly.
- `src/gui/shell/ShellCommandMenus.cpp:427-434` ("Adjust Channels Together...") calls the command by name
  and ignores the reply object, so no GUI text or layout depends on the count.
- The published schema for the command is a bare `"result_schema": {"type": "object"}`
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json:14427-14429`), so no snapshot or docs
  change is needed, and `ControlCommandsSnapshot` still passes (`logs/test-3.log`).
- The family convention is counting real changes: `vca.color_members` replies with `colored`, the number
  of channels it actually repainted (`MixerToolsTest::colouringWhatIsAlreadyColoured` asserts 0 there).
  `mixer.adjust` now follows the same rule.
- No other command in `src/core` derives a change count from `channels.size()`; the other uses of that
  expression are channel lists in read-only replies (`ControlCommandsMixer.cpp:159`,
  `ControlCommandsPdc.cpp:171`), snapshot sizes and port loops.

## Test matrix

| case | test | what it pins |
|---|---|---|
| normal path (both move) | `MixerAdjustGainTest::theCountNamesEveryChannelThatMoved` | two channels whose fader and pan both move report 2, so the count is not pinned to 1 |
| the bug | `MixerAdjustGainTest::theCountNamesOnlyTheChannelsTheMoveChanged` | a fader at `maxValue()` with pan at `1.f` stays put and is not counted: the reply is 1, and the other channel really moved (6 dB up, pan `0 -> 0.5`) |
| exhaustion (all pinned) | `MixerToolsTest::aClampOnlyAdjustmentDoesNothing`, and the corrected count in `MixerAdjustGainTest::anExtremeFiniteGainNeverWritesNaNIntoAZeroFader` | nothing moves -> 0 and no undo step; a zero fader under a saturated gain stays 0 and is not counted (1, not 2) |
| reconfiguration (list shape) | `MixerAdjustGainTest::theCountNamesEveryChannelThatMoved` | a channel named twice is one channel: `{ch(1), ch(1)}` reports 1, matching the de-duplicating write in `channelsOf` |
| undo | `MixerAdjustGainTest::theCountNamesOnlyTheChannelsTheMoveChanged`, `MixerToolsTest::channelsMoveTogether` | one undo step still restores the move; the step is recorded before the write, for every named channel, as before |
| failure path | `MixerToolsTest::mixerAdjustRejectsNaNDecibels`, `mixerAdjustRejectsNaNPan` | non-finite arguments are still refused with `InvalidArgs` and write nothing |
| audio thread | - | the handler runs on the control thread (`ControlRegistry::invoke`); the new helpers only read and write `FloatModel` values and add no allocation, lock, wait or log |
| platforms | - | plain float arithmetic and `std::clamp`, already used here; nothing Qt-version- or compiler-specific was added |

One existing assertion changed, deliberately: `MixerAdjustGainTest.cpp:109-112`, the count in
`anExtremeFiniteGainNeverWritesNaNIntoAZeroFader`, from 2 to 1. Its own scenario keeps channel 1's fader at
zero ("silence stays silence", asserted a line below), so that channel genuinely does not change; the old
count encoded the bug. Every NaN assertion in that test is untouched, and the exact count is still asserted.

## Commands and EXIT codes

All against `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-10`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-10.r1/logs/`.

1. RED, test only (product file untouched):

```
cmake --build build --target MixerAdjustGainTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^MixerAdjustGainTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?
   -> EXIT=8, "The following tests FAILED: 370 - MixerAdjustGainTest",
      FAIL! theCountNamesOnlyTheChannelsTheMoveChanged: Actual 2, Expected 1 (line 163)
      FAIL! anExtremeFiniteGainNeverWritesNaNIntoAZeroFader: Actual 2, Expected 1 (line 111)
```

2. GREEN, with the fix:

```
cmake --build build --target zene MixerAdjustGainTest MixerToolsTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^(MixerAdjustGainTest|MixerToolsTest|MixerOrderByTracksTest|ControlCommandsSnapshot)$' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?
   -> EXIT=8, but only because MixerOrderByTracksTest had not been built ("Could not find executable ... MixerOrderByTracksTest", "Not Run"): my omission, not a product failure
cmake --build build --target MixerOrderByTracksTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^(MixerAdjustGainTest|MixerToolsTest|MixerOrderByTracksTest|ControlCommandsSnapshot)$' --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?
   -> EXIT=0, 4/4 passed (MixerToolsTest, MixerOrderByTracksTest, MixerAdjustGainTest, ControlCommandsSnapshot)
```

3. Step 4b, the test proves the bug:

```
git diff -- src/core/ControlCommandsMixerTools.cpp > .../logs/fix.patch   -> DIFF_EXIT=0
git apply -R .../logs/fix.patch                                          -> REVERT_EXIT=0
cmake --build build --target zene MixerAdjustGainTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^MixerAdjustGainTest$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?
   -> EXIT=8, the same two assertions fail (Actual 2, Expected 1)
git apply .../logs/fix.patch                                             -> REAPPLY_EXIT=0
cmake --build build --target zene MixerAdjustGainTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?   -> EXIT=0
cd build/tests && ctest -R '^(MixerAdjustGainTest|MixerToolsTest)$' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?
   -> EXIT=0, 2/2 passed
```

4. Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?
   -> EXIT=0
   PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology / doc-figures
   PASS complexity ("no new item in your files") / file-length ("no new item in your files")
   RESULT: PASS
```

No new file was added: both changed files are already registered on this branch -
`tests/fork-sources.txt:3823` for `tests/src/core/MixerAdjustGainTest.cpp` and
`tests/fork-sources.txt:1866` for the product file - so the registration lists are unchanged and the
`fork-sources` gate passes on its own (`logs/gates-1.log`).

## Other findings

- `MixerAdjustGainTest.cpp`'s `anExtremeFiniteGainNeverWritesNaNIntoAZeroFader` asserted the overstated
  count (2) next to an assertion that one of the two channels does not move. It was corrected here; a
  reviewer may want the same check in other count-reporting commands, but nothing else in the tree showed
  the pattern.
