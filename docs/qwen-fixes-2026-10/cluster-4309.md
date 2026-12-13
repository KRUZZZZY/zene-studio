FIXED after QA

## QA correction

The earlier fix below still missed an angle-unit precision case: 120 events of
one unit summed to slightly less than one notch in floating point. QA changed
the accumulator to integer angle units and added a widget regression for that
sequence. The original account below describes the submitted attempt before
this correction.

Cluster 4309 — "Alt-wheel velocity changes do not match wheel distance"
(`src/gui/noteeditor/NoteCanvasKeys.cpp`, historical line 175).

## Decision

The finding describes `wheelOnNote` using only the sign of `amount`
(`const int sign = amount > 0 ? 1 : -1;`), so a multi-notch event moved velocity
one step and every sub-notch event from a high-resolution wheel moved it a full
step. That code was replaced on this branch before this job started, by commit
`98a30f7273` "fix(gui): alt-wheel velocity ignored how far the wheel turned"
(Luna cluster 4309, 2026-10-06), whose diff deletes exactly that sign:

```
-	const int sign = amount > 0 ? 1 : -1;
+	m_wheelNotches += static_cast<double>(amount) / kWheelNotchAngle;
+	const int notches = static_cast<int>(m_wheelNotches);
+	m_wheelNotches -= notches;
+	if (notches == 0) { return; }
+	const int steps = notches;
```

`98a30f7273` is an ancestor of HEAD (`be86a89e2f`, verified with
`git merge-base --is-ancestor 98a30f7273 HEAD` → true).

Current code, `src/gui/noteeditor/NoteCanvasKeys.cpp`:

- `:46` — `constexpr int kWheelNotchAngle = 120;` — one notch in angle-delta units.
- `:189-191` — the amount accumulates into `m_wheelNotches`, only whole notches
  are taken (`static_cast<int>` truncates toward zero, so negative remainders
  keep their sign), and the fraction is kept for the next event.
- `:192` — a sub-notch event applies nothing and returns.
- `:203` — velocity moves `steps * step` (`steps == notches`), clamped to
  `[MinVolume, MaxVolume]`; a 240-unit event therefore moves two steps of 5.
- `:202` — Shift+Alt time-nudge (`steps * std::max(1, m_state.gridTicks)`) and
  `:195` — Ctrl+Alt fine step (1 vs `kWheelVelocityStep` 5) share the same
  notched `steps`, so the siblings stay consistent.
- `include/NoteCanvas.h:260` — `double m_wheelNotches = 0.0;` persistent
  accumulator, added by `98a30f7273`.

That commit also landed the multi-notch guard test
`tests/src/gui/NoteEditorTest.cpp:478`
`anAltWheelMovesTheVelocityAsFarAsTheNotchesWent` (one 240-unit Alt+wheel event
over a velocity-100 note expects 110). I did not write it; I ran it, and I ran
it with the sign-only behaviour reinstated to show it catches the defect (below).

One gap in the existing coverage: fractional retention was asserted nowhere —
no test sent sub-notch events. This closure adds that assertion (test-only, no
product change):

- `tests/src/gui/NoteEditorTest.cpp:494`
  `anAltWheelKeepsFractionalNotchesUntilTheyMakeWholeOnes` — sends seven 15-unit
  Alt+wheel events (100 → unchanged), the eighth (→ 105), then one −15 event
  (→ unchanged). The old sign-only code moved 100 → 105 on the first 15-unit
  event.

## Evidence run this session

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/4309.r1/logs`.

Green, as the branch stands (existing multi-notch guard only):

```sh
cmake --build build --target NoteEditorTest -j4        # logs/build-1.log   EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure   # logs/test-1.log  EXIT=0
# 1/1 Test #497: NoteEditorTest ... Passed  1.26 sec
```

With the new fractional test added (still no product change):

```sh
cmake --build build --target NoteEditorTest -j4        # logs/build-2.log   EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure   # logs/test-2.log  EXIT=0
```

Red, with the pre-fix behaviour reinstated (temporary, reverted below). The
patch is `logs/red-revert.patch`: the four accumulation lines at
`NoteCanvasKeys.cpp:189-192` become `const int steps = amount > 0 ? 1 : -1;` —
the removed `98a30f7273` code. `git diff -- src/gui/noteeditor/NoteCanvasKeys.cpp
include/NoteCanvas.h` against HEAD is empty (0 bytes, `logs/fix-4309.patch`),
because this job makes no product change, so the 4b reverse-apply is expressed
as this reinstatement.

```sh
git diff -- src/gui/noteeditor/NoteCanvasKeys.cpp > logs/red-revert.patch   # DIFFEXIT=0
cmake --build build --target NoteEditorTest -j4        # logs/build-3-red.log  EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure   # logs/test-3-red.log  EXIT=8
# FAIL!  anAltWheelMovesTheVelocityAsFarAsTheNotchesWent()
#   Actual (note->getVolume()): 105   Expected: 110   (NoteEditorTest.cpp:491)
# FAIL!  anAltWheelKeepsFractionalNotchesUntilTheyMakeWholeOnes()
#   Actual (note->getVolume()): 105   Expected: 100   (NoteEditorTest.cpp:511)
# Totals: 60 passed, 2 failed, 0 skipped
```

So the red exit is 8, failing exactly in the two wheel-distance guards and
nowhere else (the 120-unit selection edit at `NoteEditorTest.cpp:980` still
passes under sign-only code, as expected). Restored and rebuilt:

```sh
git apply -R logs/red-revert.patch                                  # APPLY_REVERSE_EXIT=0
cmake --build build --target NoteEditorTest NoteEditorFlTest -j4    # logs/build-4-green.log  EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure   # logs/test-4-green.log  EXIT=0
cd build/tests && ctest -R '^NoteEditorFlTest$' --output-on-failure # logs/test-5-fl.log  EXIT=0
# NoteEditorTest: Passed 3.04 sec; NoteEditorFlTest: Passed 2.47 sec
git status --short   # only the test file and its registration entry
```

Gates (run before this report was written; rerun after, see Self-check):

```sh
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # logs/gates-1.log  EXIT=0
#   PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
#   PASS  no-tautology / doc-figures / complexity / file-length
#   RESULT: PASS
```

Registration: `tests/src/gui/NoteEditorTest.cpp` is an inherited test file this
job changes, so `tests/upstream-modifications.txt` gains one entry naming
cluster 4309 and the added slot; the file still ends with a newline. No new
product file, so `tests/fork-sources.txt` is untouched. The gates above pass
with both entries in place.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** I made no product change; the fix is `98a30f7273`.
  Instead I reinstated the pre-fix sign-only behaviour (`logs/red-revert.patch`):
  the two wheel-distance guards fail — `anAltWheelMovesTheVelocityAsFarAsTheNotchesWent`
  105 vs 110 and the new `anAltWheelKeepsFractionalNotchesUntilTheyMakeWholeOnes`
  105 vs 100 (`logs/test-3-red.log`, ctest EXIT=8, Totals 60 passed / 2 failed).
  Restored (`git apply -R`, APPLY_REVERSE_EXIT=0), the whole `NoteEditorTest`
  passes, EXIT=0 (`logs/test-4-green.log`), as does `NoteEditorFlTest` (the
  Ctrl fine-step / Shift-nudge variants), EXIT=0 (`logs/test-5-fl.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Both
  guards send synthetic `QWheelEvent`s with fixed angle deltas (240, and 8×15
  plus −15) synchronously via `QCoreApplication::sendEvent` to the real canvas
  widget and read the note's volume back. No timestamps, no waits, no input
  devices. The seam is the widget itself (`m_editor->canvas()` over a velocity-100
  note), exactly as the pre-existing guard drives it.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The only caller of `wheelOnNote` is `wheelEvent` (`NoteCanvasKeys.cpp:176`);
  `wheelOnNote` serves all three modifier paths from the same `steps`:
  velocity (`:203`), Ctrl+Alt fine velocity (`:195`, step 1), and Shift+Alt
  time-nudge (`:202`). All three are notched by `98a30f7273` and stay consistent.
  The one remaining sign-only wheel branch is off-note Alt+wheel → row height at
  `NoteCanvasKeys.cpp:221` (`wheelView`); that is view navigation, not velocity,
  and the finding's fix text ("Scale the change by wheel notches and retain
  partial-notch deltas") targets the velocity path, so it is left unchanged and
  listed under Other findings. Pixel-delta-only trackpad events never reach
  `wheelOnNote` (`:171-172` derive `amount` from `angleDelta` only; pixel deltas
  route to `wheelView` at `:215`) — a residual gap outside the reported
  angle-delta bug, likewise listed, not changed.
- **No collateral damage: old projects and saved data load as before.** No
  product file changes in this job (`git status --short` shows only the test
  and registration). The saved format is untouched: `wheelOnNote` still writes
  velocity/position only through the one batched `note.edit` (`:207`), clamped
  to `[MinVolume, MaxVolume]`, and no limit or check was added — in particular
  no cap on `notches`, so a legitimate multi-notch event still applies in full.
- **ALREADY-FIXED: the code that shows it.** `NoteCanvasKeys.cpp:46` defines the
  notch (120 units); `:189-191` accumulate fractional notches and retain the
  remainder; `:203` scales velocity by whole notches; `include/NoteCanvas.h:260`
  holds the accumulator. Introduced by `98a30f7273` (ancestor of HEAD), guarded
  by `NoteEditorTest.cpp:478` (multi-notch) and, from this job, `:494`
  (fractional retention).
- **Realtime, undo, commands.** No audio-thread code is touched; `wheelOnNote`
  runs on the GUI thread in `wheelEvent`. Each event that reaches a whole notch
  runs exactly one batched `note.edit` (`:207`), so a multi-notch event is one
  undo step — pinned by `altWheelChangesTheSelectionsVelocityAsOneEdit`
  (`NoteEditorTest.cpp:980`, one 120-unit event, both selected notes 100 → 105,
  one undo restores 100/100), green in `logs/test-4-green.log`. No control
  command, reversibility class or snapshot entry changes; no command file is
  touched, so the ControlCommandsSnapshot canary does not move.
- **Sibling commands.** This job's commit changes a test file, its registration
  entry and this report; no command file (`ControlCommands*`,
  `ControlReversibilityTable`, registry) is touched, and no command id is added
  or changed. The sibling-command ASK the pre-submit check derives from the
  branch diff against the fix base (the train's own files) therefore does not
  apply to this job's diff; `git show --stat HEAD` lists only the report, the
  test and its registration line.

## Other findings

- `src/gui/noteeditor/NoteCanvasKeys.cpp:221` — off-note Alt+wheel row-height
  in `wheelView` is still sign-only (`amount > 0 ? 1 : -1`): a two-notch event
  changes row height by 1 px, and a 15-unit event also changes it by 1 px. Same
  pattern as this finding, but view navigation rather than velocity; left
  unchanged (noticed, not fixed here).
- `src/gui/noteeditor/NoteCanvasKeys.cpp:171-172` — `wheelEvent` derives
  `amount` from `angleDelta` only, so pixel-delta trackpad events over a note
  never reach `wheelOnNote` (they route to `wheelView`, `:215-226`): Alt+trackpad
  over a note scrolls/zooms the view instead of changing velocity. A residual
  gap outside the reported angle-delta bug; left unchanged.
- `m_wheelNotches` is one shared accumulator never reset across target notes or
  modifier changes (`NoteCanvasKeys.cpp:189`), so a leftover fraction can spill
  into the next gesture (e.g. velocity fraction completing a Shift-nudge). The
  accumulation direction is the finding's requested fix ("retain partial-notch
  deltas"); noted, not changed.
