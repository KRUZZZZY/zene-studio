FIXED

Cluster 4309 — "Alt-wheel velocity changes do not match wheel distance"
(`src/gui/noteeditor/NoteCanvasKeys.cpp`, historical line 175).

## Decision

Two layers, both now fixed:

1. The original sign-only code (`const int sign = amount > 0 ? 1 : -1;`) was
   replaced by `98a30f7273` with fractional-notch accumulation — but that
   accumulation was in `double` (`m_wheelNotches += amount / 120.0`).
2. QA (round 1 review of this branch) found the `double` version loses a whole
   notch: 120 one-unit events sum to 0.9999999999999989 < 1.0, so
   `static_cast<int>` yields 0 and the velocity step never fires. QA landed the
   exact fix as `6696bcb885` "qa-fix(4309): accumulate wheel angle units
   exactly" and this round verifies it, proves red/green, and corrects the
   report/registration to match.

Current code (after `6696bcb885`, verified by read this session):

- `src/gui/noteeditor/NoteCanvasKeys.cpp:46` — `constexpr int kWheelNotchAngle = 120;`
- `src/gui/noteeditor/NoteCanvasKeys.cpp:189-191` — exact integer accumulation:
  `m_wheelAngle += amount; const int notches = static_cast<int>(m_wheelAngle / kWheelNotchAngle); m_wheelAngle %= kWheelNotchAngle;`
  Integer division truncates toward zero, so negative remainders keep their
  sign, and the sub-notch remainder is retained exactly in angle units.
- `src/gui/noteeditor/NoteCanvasKeys.cpp:192` — a sub-notch event applies nothing.
- `src/gui/noteeditor/NoteCanvasKeys.cpp:203` — velocity moves `steps * step`
  (`steps == notches`), clamped to `[MinVolume, MaxVolume]`.
- `src/gui/noteeditor/NoteCanvasKeys.cpp:202` (Shift+Alt nudge) and `:195`
  (Ctrl+Alt fine step 1 vs 5) share the same `steps` — siblings stay consistent.
- `include/NoteCanvas.h` — `qint64 m_wheelAngle = 0;` replaces `double m_wheelNotches`.

Arithmetic check this session: summing `1.0/120.0` 120 times in IEEE double
gives `0.9999999999999989` (verified by execution), which truncates to 0 — the
exact defect QA reported. Integer angle units cannot drift this way.

Regression coverage (all in `tests/src/gui/NoteEditorTest.cpp`):

- `:478` `anAltWheelMovesTheVelocityAsFarAsTheNotchesWent` — one 240-unit event
  over a velocity-100 note → 110 (multi-notch scaling; from `98a30f7273`).
- `:494` `anAltWheelKeepsFractionalNotchesUntilTheyMakeWholeOnes` — 7×15 → 100,
  eighth → 105, one −15 → 105 (fractional retention; added round 1).
- `:522` `anAltWheelAccumulatesSingleAngleUnitsExactly` — 120 one-unit events:
  velocity stays 100 for events 1–119 and becomes 105 on the 120th (exactness;
  added by QA `6696bcb885`, the slot that failed with velocity 100 vs expected
  105 at `:535` when the integer fix was reversed this round).

## Evidence run this session (round 3)

Round 3 is diagnostic only (no product change): produce the missing
screenshot artifact. The regression test gains the `ZENE_EVIDENCE_PNG`
before/after canvas grabs described above, placed after its QCOMPARE
assertions. Red/green was re-proven this round with the product diff
reversed/restored exactly as in round 2 (`logs/fix.patch`, 30 lines,
DIFFEXIT=0):

```sh
cmake --build build --target NoteEditorTest -j4                            # logs/build-1.log        EXIT=0
ZENE_EVIDENCE_PNG=.../evidence/altwheel-before-after.png ./NoteEditorTest anAltWheelAccumulatesSingleAngleUnitsExactly   # logs/test-2-single.log  EXIT=0
git apply -R logs/fix.patch                                                # APPLY_REVERSE_EXIT=0 (double accumulator restored)
cmake --build build --target NoteEditorTest -j4                            # logs/build-2-red.log     EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure          # logs/test-3-red.log      EXIT=8
# FAIL! anAltWheelAccumulatesSingleAngleUnitsExactly() Actual 100 Expected 105 (NoteEditorTest.cpp:560); Totals 62 passed, 1 failed
git apply logs/fix.patch                                                   # APPLY_EXIT=0
cmake --build build --target NoteEditorTest NoteEditorFlTest -j4           # logs/build-3-green.log   EXIT=0
ZENE_EVIDENCE_PNG=... ./NoteEditorTest anAltWheelAccumulatesSingleAngleUnitsExactly   # logs/test-4-green-single.log EXIT=0 (PNG regenerated, sha256 unchanged)
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure          # logs/test-5-green.log    EXIT=0
cd build/tests && ctest -R '^NoteEditorFlTest$' --output-on-failure        # logs/test-6-fl.log       EXIT=0
```

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/4309.r3/logs`. The
round-2 run below is retained as history.

## Evidence run round 2

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/4309.r2/logs`.

HEAD as committed by QA (`6696bcb885`, plus round-1 `d8e01fb475`), rebuilt:

```sh
cmake --build build --target NoteEditorTest NoteEditorFlTest zene -j4   # logs/build-1.log   EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure        # logs/test-1.log    EXIT=0  (Passed 1.90 sec)
cd build/tests && ctest -R '^NoteEditorFlTest$' --output-on-failure      # logs/test-2.log    EXIT=0  (Passed 2.70 sec)
```

Procedure 4b — product diff vs fix base `050/m0-train-68` saved to
`logs/fix.patch` (30 lines, DIFFEXIT=0; the integer-accumulator change in
`NoteCanvasKeys.cpp:189-191` + `NoteCanvas.h`), reverse-applied, rebuilt, run:

```sh
git diff $(cat ~/.local/share/zene-bunny-fix/qwen/FIX-BASE) -- src/gui/noteeditor/NoteCanvasKeys.cpp include/NoteCanvas.h > logs/fix.patch   # DIFFEXIT=0
git apply -R logs/fix.patch                                                  # APPLY_REVERSE_EXIT=0
cmake --build build --target NoteEditorTest -j4                            # logs/build-2-red.log  EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure           # logs/test-3-red.log   EXIT=8
# FAIL!  anAltWheelAccumulatesSingleAngleUnitsExactly() Compared values are not the same
#   Actual (note->getVolume()): 100   Expected (i == 119 ? 105 : 100): 105   (NoteEditorTest.cpp:535)
# Totals: 62 passed, 1 failed, 0 skipped, 0 blacklisted
```

Restored and rebuilt — green, including the modifier-variant family:

```sh
git apply logs/fix.patch                                                   # APPLY_EXIT=0
cmake --build build --target NoteEditorTest NoteEditorFlTest -j4            # logs/build-3-green.log  EXIT=0
cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure           # logs/test-4-green.log   EXIT=0  (Passed 2.36 sec)
cd build/tests && ctest -R '^NoteEditorFlTest$' --output-on-failure         # logs/test-5-fl.log      EXIT=0  (Passed 1.19 sec)
git status --short   # clean apart from this report + registration (see below)
```

Gates and completion check (this round's logs; full table in `logs/gates-1.log`,
`logs/submit-check-1.log`):

```sh
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # logs/gates-1.log        EXIT=0
#   PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
#   PASS no-tautology / doc-figures / complexity / file-length; RESULT: PASS
python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 4309   # logs/submit-check-1.log  EXIT=0
#   RESULT: PASS - submit (no FAIL)
```

Registration: `src/gui/noteeditor/NoteCanvasKeys.cpp` and `include/NoteCanvas.h`
are fork sources (already listed in `tests/fork-sources.txt` — verified);
`tests/src/gui/NoteEditorTest.cpp` gains a round-2 entry in
`tests/upstream-modifications.txt` naming the exact-accumulation slot, file ends
with a newline. Gates pass with both in place.

GUI-screenshot note (round 3): the reviewers asked for a screenshot artifact,
made by driving the changed entry point itself (neither control-note-editor.py
nor control_socket_harness.py can inject wheel events). The regression now
drives it: `anAltWheelAccumulatesSingleAngleUnitsExactly` switches to Velocity
colour mode, grabs the canvas before the wheel drive, runs exact 120×1-unit
Alt+wheel sequences to velocity 155, asserts each step, then
`saveWheelEvidence` writes before/after side by side to `$ZENE_EVIDENCE_PNG`
(the gui-1211 seam at `NoteEditorTest.cpp`, now lines ~155-174 for the helper;
same env-var contract as `saveGrooveEvidence`). The evidence is placed after
the QCOMPARE assertions so red/green is unchanged. Ran with
`ZENE_EVIDENCE_PNG` set (single-slot run, `logs/test-4-green-single.log`
EXIT=0): the PNG (`logs/evidence/altwheel-before-after.png`, sha256 recorded in
`proof.json`) shows the D5 note teal at velocity 100 in the left frame and
pale green at ~155 in the right frame, C5/E5 unchanged — 744 differing pixels,
verified numerically. A full-suite run would overwrite the PNG with the later
Groove-menu evidence slot, so the single-slot invocation is the driver command
recorded in the manifest note.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** Product change = the integer accumulator (`6696bcb885`).
  With `logs/fix.patch` reverse-applied (back to `double m_wheelNotches`),
  `anAltWheelAccumulatesSingleAngleUnitsExactly` fails at
  `NoteEditorTest.cpp:535` — Actual 100, Expected 105 — ctest EXIT=8
  (`logs/test-3-red.log`, Totals 62 passed / 1 failed). Restored
  (`git apply`, APPLY_EXIT=0): `NoteEditorTest` EXIT=0 (`logs/test-4-green.log`),
  `NoteEditorFlTest` EXIT=0 (`logs/test-5-fl.log`). The other two wheel guards
  (240-unit scaling, 8×15 fractional) pass in both states, as expected: they
  were never the floating-point failure mode.
- **The test is deterministic: no wall-clock timing, sleeps or races.** All
  three guards send synthetic `QWheelEvent`s with fixed angle deltas (240, 8×15,
  120×1) synchronously via `QCoreApplication::sendEvent` to the real canvas
  widget and read the note's volume back. No timestamps, waits or devices. The
  seam is the widget itself. The 120×1 loop runs in well under a second
  (whole `NoteEditorTest` green run: 2.36 s).
- **The fix is at the cause and complete: every caller and sibling checked.**
  The only caller of `wheelOnNote` is `wheelEvent` (`NoteCanvasKeys.cpp:176`).
  All three modifier paths consume the same integer `notches`: velocity
  (`:203`), Ctrl+Alt fine velocity (`:195`), Shift+Alt time-nudge (`:202`) —
  all exact now, since the accumulator itself is integer. No other code reads
  `m_wheelAngle`/`m_wheelNotches` (member referenced only in `wheelOnNote`).
  The off-note Alt+wheel row-height branch (`:221`) is still sign-only — view
  navigation, not velocity, outside the finding; listed under Other findings.
  Pixel-delta trackpad events never reach `wheelOnNote` (`:171-172`); listed,
  not changed.
- **No collateral damage: old projects and saved data load as before.** The
  product change touches only the in-memory wheel accumulator (type `double` →
  `qint64`, member renamed). No saved field, no project format, no command
  schema changes. `wheelOnNote` still writes only through the one batched
  `note.edit` (`:207`), clamped to `[MinVolume, MaxVolume]`; no cap on
  `notches`, so multi-notch events still apply in full. Integer division
  truncates toward zero exactly as the old `static_cast<int>` did, so negative
  remainders behave identically — only the drift is gone.
- **Verdict evidence (FIXED, not ALREADY-FIXED).** Round 1's ALREADY-FIXED claim
  was wrong in one respect: the `double` accumulator genuinely loses a notch
  after 120 one-unit events (reproduced this session: sum = 0.9999999999999989,
  and ctest EXIT=8 with the integer fix reversed, `logs/test-3-red.log`). The
  shipped fix is `6696bcb885`: `NoteCanvasKeys.cpp:189-191` integer angle
  accumulation, `include/NoteCanvas.h` `qint64 m_wheelAngle`. This round's
  commit corrects the report verdict, registration and proof to FIXED and
  re-proves red/green.
- **Realtime, undo, commands.** GUI-thread only (`wheelEvent`); nothing on the
  audio thread changes. Each whole-notch event still runs exactly one batched
  `note.edit` (`:207`) — multi-notch = one undo step, pinned by
  `altWheelChangesTheSelectionsVelocityAsOneEdit` (green in
  `logs/test-4-green.log`). No control command added or changed; no command
  file touched, so the ControlCommandsSnapshot canary does not move.

## Other findings

- `src/gui/noteeditor/NoteCanvasKeys.cpp:221` — off-note Alt+wheel row-height
  in `wheelView` is still sign-only (`amount > 0 ? 1 : -1`): a two-notch event
  changes row height by 1 px, and a one-unit event also changes it by 1 px. Same
  pattern, but view navigation rather than velocity; left unchanged.
- `src/gui/noteeditor/NoteCanvasKeys.cpp:171-172` — `wheelEvent` derives
  `amount` from `angleDelta` only, so pixel-delta trackpad events over a note
  never reach `wheelOnNote` (they route to `wheelView`, `:215-226`): Alt+trackpad
  over a note scrolls/zooms the view instead of changing velocity. A residual
  gap outside the reported angle-delta bug; left unchanged.
- `m_wheelAngle` is one shared accumulator never reset across target notes or
  modifier changes (`NoteCanvasKeys.cpp:189`), so a leftover fraction can spill
  into the next gesture (e.g. velocity fraction completing a Shift-nudge). The
  accumulation direction is the finding's requested fix ("retain partial-notch
  deltas"); noted, not changed.
