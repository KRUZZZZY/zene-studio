FIXED

# Controller lane cursor survives a clip switch (cluster new-p8-173)

Finding: `src/gui/noteeditor/NoteLaneKeys.cpp` (Luna patrol, "BUG 4", historical lines 307-321, 344).

## Verdict: REAL (verified in this session)

`ControllerKeys` is a long-lived, per-lane-widget object (`src/gui/noteeditor/ControllerLaneView.cpp:54`,
`lanekeys::attachControllerLane(this, editor)`) carrying a bare tick cursor `m_tick`
(`NoteLaneKeys.cpp`, `int m_tick = 0;`). It resolves the current clip dynamically through the editor
(`m_editor->clip()`) and never re-validates the tick when the clip changes or shrinks: the ctor
connects to nothing, and `NoteEditor::setClip()` emitting `clipChanged()`
(`src/gui/noteeditor/NoteEditor.cpp:231`) is never observed by this class.

Of the key handlers, only movement re-clamps (`step()` and `End`, which compute their own bound
from the current clip). The value-edit keys write at the stale tick verbatim: `change()` clamps only
the value, `write()` appends the tick unchecked, and `Insert`/`Delete`/`Backspace` pass `m_tick`
straight through. Downstream nothing saves it: `readPoints()` in
`src/core/ControlCommandsClipControllers.cpp:79` rejects only negative ticks, and
`MidiClipControllers::setPoints()` only stable-sorts/dedupes.

Reproduced first, before any fix (see Commands):

- Park the cursor with `End` on the long fixture clip (ends at tick 383), switch to a 48-tick clip via
  `setClip()`, press `Up`: the point lands at **tick 383 on a 48-tick clip**. The a11y readout likewise
  says `cc:1 at 2.4.4.11: 64` - the old clip's position - after the switch.
- Same when the *same* clip shrinks (`changeLength(TimePos(48))`) with the cursor parked at its end.

## Fix

`src/gui/noteeditor/NoteLaneKeys.cpp` (+40/-8), `ControllerKeys` only:

- `clampCursor()` - mutating re-clamp of `m_tick` into the current clip, with the same bound `End`
  and `step()` already used (`std::max(0, (int64)length - 1)`, 64-bit so a cursor near
  `tick_t`'s maximum cannot wrap), null-guarded against a null editor/clip. Called at the top of
  `handle()` (so every key, including the movement keys, starts from an in-range cursor) and of
  `write()` (belt-and-braces: no caller can emit an out-of-range tick; the cursor reset itself runs
  no command, so one keypress stays one `clip.controllers_set` journal checkpoint = one undo step).
- `cursorTick()` - the read-only twin for the const read paths that fire without keys: the a11y mark
  lambda, `currentValue()`, `onPoint()` and `value()`. `toPoint()` deliberately still searches from
  the raw `m_tick` (Ctrl+arrow jumps to a real point; `handle()` has already clamped it before
  `move()` runs, so the two are identical on the only path that reaches it).

A lazy clamp from the current clip length was chosen over a `clipChanged` connection because
`NoteEditor::refresh()` emits `stateChanged` (not `clipChanged`) on data changes, so an event-driven
reset would miss the same-clip-shrinks case. Downstream is deliberately untouched: points past a
clip's current length are legitimate (the clip can regrow; `readPoints`/`setPoints` and whole-lane
replaces from the item list and the mouse path share that command), so the fix belongs in the
keyboard cursor, not in the shared command.

### Siblings checked, deliberately unchanged

- `ExpressionKeys` (same file) - its cursor is id-based with a `firstSelected(notes)` fallback
  (`NoteLaneKeys.cpp:144-152`), so it degrades safely across clips; no reset added, by design.
- `End`/`Home`/`step()` movement semantics - unchanged; the clamp only brings the *starting* tick
  into range before they run.
- Mouse path (`ControllerLaneView.cpp`, same `clip.controllers_set`) - pointer ticks are already on
  the shown clip; untouched.
- No new control commands, no header change, no realtime-thread code (GUI event filter over a plain
  `int`); `NoteLaneKeys.cpp` is already fork-NEW (`tests/fork-sources.txt`), so no registration
  change was needed and `feature_check.py` passes both source lists.

## Regression tests

`tests/src/gui/CanvasKeyboardTest.cpp`, two new slots using the existing idiom of
`theControllerLaneEditsPointsAtItsCursor` (`setControllerLane("cc:1")`, find `noteControllerLane`,
`QTest::keyClick`, assert on `m_clip->controllers().lane(...)->points`):

- `theControllerCursorDoesNotSurviveAClipSwitch` - park at the long clip's end with `End`, switch to a
  second 48-tick `MidiClip` on the same track, press `Up`; asserts exactly one point with `tick < 48`
  and that the readout no longer names the old tick. Also captures the lane widget
  (`ZENE_LANE_CAPTURE_DIR`) - the proof screenshot shows the cursor mark inside the short clip with
  the point Up wrote.
- `theControllerCursorClampsWhenTheClipShrinks` - same clip, `End`, `changeLength(TimePos(48))`,
  `Up`; same assertions, covering the refresh-only path a `clipChanged` fix would miss.

Without the fix both fail on the write itself:
`FAIL! ... 'shown->points.front().tick < 48' returned FALSE. (point at tick 383 on a 48-tick clip)`.
With the fix the whole `CanvasKeyboardTest` family passes (23 passed + the 2 new slots, exit 0).

## Commands (all from this session; logs in `…/runs/new-p8-173.r1/logs/`)

| # | Command | Exit |
|---|---------|------|
| 1 | `cmake --build build --target CanvasKeyboardTest -j4 > build-1.log 2>&1` | 0 |
| 2 | `ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-red-1.log 2>&1` (from `build/tests`) | 8 - new tests fail on the stale readout `cc:1 at 2.4.4.11: 64` |
| 3 | `cmake --build build --target CanvasKeyboardTest -j4 > build-2.log 2>&1` (assertions reordered so the write fails first) | 0 |
| 4 | `ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-red-2.log 2>&1` | 8 - `point at tick 383 on a 48-tick clip` (both variants) |
| 5 | `cmake --build build --target CanvasKeyboardTest zene -j4 > build-3.log 2>&1` (fix applied) | 0 |
| 6 | `ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-green-1.log 2>&1` | 0 |
| 7 | `git diff -- src/gui/noteeditor/NoteLaneKeys.cpp > logs/fix.patch` (104 lines) | 0 |
| 8 | `git apply -R logs/fix.patch` | 0 |
| 9 | `cmake --build build --target CanvasKeyboardTest -j4 > build-4.log 2>&1` | 0 |
| 10 | `ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-red-3.log 2>&1` | 8 - both new tests fail again without the fix |
| 11 | `git apply logs/fix.patch` | 0 |
| 12 | `cmake --build build --target CanvasKeyboardTest -j4 > build-5.log 2>&1` | 0 |
| 13 | `ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-green-2.log 2>&1` | 0 |
| 14 | `python3 …/qwen/feature_check.py <worktree> > feature-check-1.log 2>&1` | 0 (8 PASS) |
| 15 | `cmake --build build --target CanvasKeyboardTest -j4 > build-6.log 2>&1` (capture added to the test) | 0 |
| 16 | `ZENE_LANE_CAPTURE_DIR=…/logs/capture ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-green-3.log 2>&1` (from `build/tests`) | 0 |
| 17 | `git apply -R logs/fix.patch` (final test file, proof with fix reverted) | 0 |
| 18 | `cmake --build build --target CanvasKeyboardTest -j4 > build-7.log 2>&1` | 0 |
| 19 | `ZENE_LANE_CAPTURE_DIR=…/logs/capture-red ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-red-4.log 2>&1` | 8 - `point at tick 383 on a 48-tick clip` (both variants) |
| 20 | `git apply logs/fix.patch` | 0 |
| 21 | `cmake --build build --target CanvasKeyboardTest zene -j4 > build-8.log 2>&1` | 0 |
| 22 | `ZENE_LANE_CAPTURE_DIR=…/logs/capture ctest -R '^CanvasKeyboardTest$' --output-on-failure > test-green-4.log 2>&1` | 0 |
| 23 | `python3 …/qwen/feature_check.py <worktree> > feature-check-2.log 2>&1` | 0 (8 PASS) |

Notes: one build attempt (row 9's first try) was killed by a 45-minute shell timeout while queued
behind the shared build guard (empty `build-4.log`, exit 130) and was rerun - not a build failure.
Two ctest attempts with `--test-dir build/tests` were refused by the bunny guard (exit 97, "run ctest
from `<lane>/build/tests`") and rerun from that directory.

## Self-check

### Verdict evidence
REAL, reproduced in this session before the fix: `test-red-2.log`/`test-red-4.log` show
`point at tick 383 on a 48-tick clip` for both the switch and the shrink variant, and
`test-red-1.log` shows the stale readout `cc:1 at 2.4.4.11: 64` after switching clips.

### Red / green
Rows 17-19 (fix reverted, final tests): exit 8, both new tests fail on the out-of-range point.
Rows 20-22 (fix re-applied): exit 0, whole `CanvasKeyboardTest` family passes. The earlier
independent cycle (rows 7-13) shows the same pair on the pre-capture test file.

### Determinism
No sleeps, wall-clock timing or races: the tests drive `End`, `setClip()`/`changeLength()` and `Up`
synchronously through `QTest::keyClick` on the lane widget and assert on the clip's stored points and
the a11y readout string. The seam is the editor itself (`NoteEditor::setClip`, `MidiClip::changeLength`);
the only environment input is the optional capture directory, which is a no-op when unset.

### Collateral damage
`git diff --stat`: only `NoteLaneKeys.cpp` (+40/-8) and the test file (+53). No downstream command,
no loading path and no saved-data format changed; points past a clip's length remain legal for
every other caller. `feature_check.py` passes (rows 14, 23): fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length.

### Realtime / undo / commands
Nothing new on any audio/render thread - GUI event-filter code over a plain `int`, no allocation or
locking added on a per-period path. The clamp runs no command; each edit stays exactly one
`clip.controllers_set` journal checkpoint (`ControlCommandsClipControllers.cpp:117-118`), i.e. one
keypress = one undo step, unchanged. No control commands added (the snapshot canary is untouched).

### GUI proof (src/gui change)
`logs/capture/lane-cursor-after-clip-switch.png`
(sha256 `6d3b0bcdb4140b8df5622ea5b6048071fc1ebf4810ee6d24147389958159a380`): driven by
`theControllerCursorDoesNotSurviveAClipSwitch` - `End` on the long clip, `setClip` to the 48-tick
clip, `Up`, focus the lane, `widget->grab()`. The picture shows the CC 1 lane head-on with the
cursor mark at the start of the short clip and the point `Up` wrote on it (value 64) - the driven
interaction and the resulting state, not a pre-action frame.

### Registration
`NoteLaneKeys.cpp` was already listed in `tests/fork-sources.txt` (fork-NEW) and
`tests/all-sources.txt`; neither list changed, and the registration gates pass (rows 14, 23). The
test file is an existing inherited test extended with two slots; the file-length/complexity gates
report no new item.

## Other findings

- `ExpressionKeys::m_cursorId` (same file) is id-based with a safe fallback, but note ids are only
  unique within a clip - after a switch the old id can match an unrelated note in the new clip and
  the cursor would silently land on it. Not part of this finding; left unchanged.
- `toPoint()` can park the cursor on a point past the clip's current length (points legitimately
  exist there). The next value edit then clamps to the clip end rather than editing that point;
  noted as intended for this fix, since the finding only requires the cursor not to write
  out-of-range on a clip it does not belong to.
