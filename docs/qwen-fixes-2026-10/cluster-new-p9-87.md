FIXED

# new-p9-87: Controller lane drawing can overflow signed tick arithmetic

## Verdict evidence

REAL, reproduced this session. `tick_t` is `std::int32_t`
(`include/LmmsTypes.h:35`), and `NoteGrid::tickAtX`
(`src/gui/noteeditor/NoteGrid.cpp:237`) is unbounded above
(`setScrollTicks`, `NoteGrid.cpp:90-94`, clamps only the low end);
the editor's own scrollbar sync builds its range from the clip length
(`src/gui/noteeditor/NoteEditor.cpp:437`), so near-INT_MAX scrolls
are within the editor's normal reach. Three unchecked sites in
`src/gui/noteeditor/ControllerLaneView.cpp` then overflowed:

- `drawTo` (was line 219): `for (int t = ...; t <= ...; t += step)`
  steps an `int` past the final tick; at `INT_MAX` that is signed
  overflow (UB) and in practice wraps negative and keeps inserting
  bogus points (an unbounded sweep - the first RED attempt with a
  12-tick step timed out at 120 s waiting for it to finish; the
  round-2 RED instead ran past the 4096-point commit limit,
  `test-red-new.log`).
- `paintStroke` (was line 154):
  `std::max(m_firstTick, m_lastTick) + std::max(1, m_state.gridTicks)`
  overflows when the high tick is within one grid step of INT_MAX.
- `snappedTick` (was line 87), the feeder for `m_firstTick`/
  `m_lastTick`/`tick`:
  `static_cast<int>(m_state.grid.tickAtX(x))` with no range clamp -
  the double-to-int conversion itself is UB out of range.

`NoteGrid::snapDown` (`NoteGrid.cpp:247-251`, floor, result <= tick)
is safe at INT_MAX and was kept; `snap` (line 241-245, rounds up)
was deliberately not used.

## Fix (`src/gui/noteeditor/ControllerLaneView.cpp` only)

- `tickAtClamped()` (lines 86-95): clamps the `tickAtX` double to
  `[0, INT_MAX]` before converting (also maps NaN to 0). Used by
  `snappedTick` (line 99), `pointerReadout` (line 134, was 122) and
  `paintCurve` (line 152, was 140) - the three sibling casts named
  in the brief, kept consistent.
- `paintStroke` (lines 166-168): the band end is computed in
  `int64_t` and saturated at `INT_MAX` before the double conversion.
- `drawTo` (lines 232-239): the span and the loop iterator are
  `int64_t`; the stored key is the narrowed `int` (provably in
  range, both ends were clamped ints). A 64-bit iterator can still
  sweep a huge span when `snappedTick` saturates at INT_MAX from a
  far-away start - that is the pre-existing behaviour for any huge
  stroke and is unchanged; the fix removes the overflow/wrap, not
  the work.

Downstream accepts a point clamped at INT_MAX:
`tickProperty()` is `0..0x7fffffff` (`src/core/ControlVocabulary.cpp:117-120`)
and `readPoints` (`src/core/ControlCommandsClipControllers.cpp:79`)
rejects only `tick < 0`. A wrapped negative tick therefore used to
make the whole `clip.controllers_set` fail (no bogus tick reaches
the project), which is exactly the RED failure below. `commit()`
still sends ONE `clip.controllers_set` (one undo step); the `-1`
sentinel for `m_firstTick`/`m_lastTick` (`cancelDrag` lines 184-185)
is untouched (clamping happens before any sentinel is set).

## Regression test

`tests/src/gui/NoteEditorTest.cpp`,
`aStrokeAtTheLastTicksOfTheClipStaysInRange` (after
`aStrokeInTheControllerLaneIsOneEdit`): at the minimum zoom
(0.02 px/tick) a 20000-tick grid step is 400 px, so the stroke fits
entirely inside the lane widget. Scroll is set to tick 2147460000;
the test presses the lane at (1,3), drags to (401, height-4) -
both asserted inside `lane->rect()` - and releases. Snapped ticks:
2147460000 → 2147480000 (the last snapped tick below INT_MAX); the
bottom-right corner's raw tick is already past INT_MAX, so the
feeder clamp is exercised too. It asserts exactly those two points
were committed, that the lane readout names the pointer's high-tick
position, then undoes. Without the fix the stepping loop wraps past
INT_MAX into negative ticks and the commit is refused (round-2 RED:
`clip.controllers_set refused: at most 4096 points`, no lane
committed, exit 1). The full editor window is then captured to
`$ZENE_EVIDENCE_PNG`
(`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-87.r2/logs/lane-stroke.png`,
sha256 `71ac3757263d554ca16b7a39ebfbe384c46d81a34222ac978f5463a6daa2b989`,
opened and checked this round): the ruler reads bars
11,184,694–11,184,811, the committed CC1 curve descends across the
lane to a visible endpoint dot at the bottom near x≈540, and the
readout box reads `11184792.4.3.10: 4 (pointer at 4)` - the
high-tick bar position with the drawn value. (Round 1 captured the
lane mid-stroke with pointer positions a hundred million pixels
outside the widget; round 2 replaces it.)

No new control command; no audio-thread code touched (GUI thread
only); undo stays one step (asserted in the test). Existing tests
unchanged and passing, including `aStrokeInTheControllerLaneIsOneEdit`
(exactly 5 points for ticks 0..48).

## Commands and EXIT codes (all output in the r2 log folder unless noted)

Round 1 (r1 logs, preserved): RED build exit 2 (QCOMPARE nested in
QVERIFY2), then 0; RED 12-tick plan exit 124 (timeout, unfixed sweep);
RED wide-step exit 1 (`a point needs tick >= 0`); GREEN exit 0; family
exit 0; 4b revert/reapply exit 0/0 with RED exit 1 / GREEN exit 0; app
build exit 0; gates exit 0 (8 PASS).

Round 2 (visible stroke + new capture):

| step | command | EXIT |
|---|---|---|
| fix.patch extract | `git diff be86a89e2f HEAD -- src/gui/noteeditor/ControllerLaneView.cpp > .../logs/fix.patch` | 0 (the r1 `--` form diffed HEAD against the committed fix and was empty; base-vs-HEAD is the product diff) |
| revert + rebuild | `git apply -R .../logs/fix.patch` (0), `cmake --build build --target NoteEditorTest -j4 > .../logs/build-1.log 2>&1` | 0 |
| RED (old test) | `cd build/tests && timeout 120 ./NoteEditorTest aStrokeAtTheLastTicksOfTheClipStaysInRange > .../logs/test-red-old.log 2>&1` | 1 - `tick >= 0` refusal, `'mod != nullptr' returned FALSE` |
| reapply | `git apply .../logs/fix.patch` | 0 |
| build (new test) | `cmake --build build --target NoteEditorTest -j4 > .../logs/build-3.log 2>&1` (build-2 exit 2: `musicaltime` undeclared - include added) | 0 |
| GREEN (new test) | `ZENE_EVIDENCE_PNG=.../logs/lane-stroke.png ./NoteEditorTest aStrokeAtTheLastTicksOfTheClipStaysInRange > .../logs/test-green-new2.log 2>&1` (first attempt exit 1: readout names the raw pointer tick, not the snapped one - check corrected) | 0 - PASS, Totals 3 passed |
| 4b revert + rebuild | `git apply -R .../logs/fix.patch` (0), `build-5-redproof.log` | 0 |
| 4b RED (new test) | same test, `test-red-new.log` | 1 - `clip.controllers_set refused: at most 4096 points`, FAIL at `'mod != nullptr'` |
| 4b reapply + rebuild | `git apply .../logs/fix.patch` (0), `build-6-greenproof.log` | 0 |
| 4b GREEN (new test) | `ZENE_EVIDENCE_PNG=.../logs/lane-stroke.png ./NoteEditorTest ... > .../logs/test-green-proof.log 2>&1` | 0 - PASS; png sha256 `71ac3757...` (stable across runs) |
| family | `cd build/tests && ctest -R "^(NoteEditorTest|LaneReadoutTest)$" --output-on-failure > .../logs/test-family-1.log 2>&1` | 0 (both Passed) |
| gates | `python3 .../feature_check.py <worktree> > .../logs/feature-check-r2.log 2>&1` | 0 |
| app build | `cmake --build build --target zene -j4 > .../logs/build-zene-r2.log 2>&1` | 0 |

## Self-check

- **ASK: the regression test FAILS with the product change reverted
  and PASSES with it (exit codes).** Yes, proven twice: round 1
  (`test-redproof.log` exit 1 / `test-greenproof.log` exit 0) and
  round 2 with the rewritten visible stroke (`test-red-new.log`
  exit 1 - `clip.controllers_set refused: at most 4096 points`;
  `test-green-proof.log` exit 0 - PASS, Totals 3 passed). Both used
  `git apply -R logs/fix.patch` + rebuild (exit 0) then
  `git apply logs/fix.patch` + rebuild (exit 0).
- **ASK: the test is deterministic: no wall-clock timing, sleeps or
  races (name the seam or injected values).** Yes: no `QTest::qWait`,
  no timers, no sleeps. It injects exact pixel positions through
  `QTest::mousePress`/`mouseMove`/`mouseRelease` on the lane widget
  itself (asserted inside `lane->rect()`), with grid step (20000
  ticks), scroll (2147460000) and zoom (0.02 px/tick) set explicitly,
  so every snapped tick is computed, not raced. The minimum-zoom
  seam keeps the whole stroke on screen; the wide step keeps the
  unfixed wrap finite (it trips the 4096-point commit limit instead
  of sweeping ~4 billion ticks - the 12-tick version timed out at
  120 s in round 1).
- **ASK: the fix is at the cause and complete: every caller and
  sibling checked and consistent.** The three overflowing sites
  (`drawTo`, `paintStroke`, `snappedTick`) are fixed, and the two
  sibling casts named in the brief (`paintCurve`, `pointerReadout`)
  now use the same `tickAtClamped` helper. `commit()` is unchanged
  (one `clip.controllers_set`, one undo step) and now receives only
  in-range ticks. The parallel `tickAtX` casts in
  `NoteCanvasGestures.cpp`/`NoteCanvasInput.cpp`/`NoteEditorParts.cpp`
  have no stepping loop (no overflow) and are listed under Other
  findings for a follow-up, deliberately not touched here.
- **ASK: no collateral damage: old projects and saved data still
  load as before, and any limit or check does not hit other callers
  that legitimately exceed it.** The clamp only affects ticks
  outside `[0, INT_MAX]`, which no saved project can contain
  (`readPoints` already rejected `tick < 0`; `NoteGrid::snapDown`
  result is <= its input). In-range behaviour is byte-identical:
  the clamp is a no-op in range and the int64 loop visits exactly
  the same ticks, so `aStrokeInTheControllerLaneIsOneEdit` (exactly
  5 points, ticks 0..48) still passes, as do both full suites
  (`test-family-final.log`, exit 0). Loading is untouched.
- **ASK: if ALREADY-FIXED or FALSE-POSITIVE, the code (file:line)
  or contract that shows it.** Not applicable - the verdict is
  FIXED; see the evidence section above.
- **Decision with evidence**: REAL - see above; the scouting claims
  were verified line by line against the current tree and
  reproduced by the RED run.
- **Deterministic regression test**: `aStrokeAtTheLastTicksOfTheClipStaysInRange`
  fails without the fix (EXIT=1, wrapped negative ticks refused by
  `clip.controllers_set`) and passes with it (EXIT=0); no sleeps,
  no timing, no skip macros. Proven by the 4b revert/reapply cycle
  above.
- **Fix at the cause, complete**: all three named sites fixed, plus
  the two sibling casts (`paintCurve`, `pointerReadout`) routed
  through the same clamp. The parallel `tickAtX` casts in
  `NoteCanvasGestures.cpp`, `NoteCanvasInput.cpp`,
  `NoteEditorParts.cpp` have no `+= step` loop and are out of this
  unit's scope (listed below).
- **No collateral damage**: behaviour for in-range ticks is
  byte-identical (clamp is a no-op in range; int64 iteration visits
  the same ticks); the existing 5-point stroke test and both suites
  pass; saved projects load as before (downstream validation
  unchanged; a clamped INT_MAX point is in the accepted range).
- **Realtime/undo/commands**: GUI thread only; no new allocation,
  lock or log on any audio path; no new control command; undo
  remains one `clip.controllers_set` step.
- **Registration and gates**: `tests/upstream-modifications.txt`
  gained the two entries (file ends with a newline); `feature_check.py`
  all 8 gates PASS (exit 0). No header changed, so no extra rebuild
  scope; `zene` rebuilt exit 0.
- **GUI evidence**: `lane-stroke.png` (sha256 above, r2) is the
  post-release editor window: ruler at bars ~11.18M, the committed
  CC1 curve with its endpoint dot at the bottom of the lane, and
  the readout `11184792.4.3.10: 4 (pointer at 4)` naming the
  high-tick position - the changed entry point (mouse press/drag/
  release on the lane widget) and the state it leaves, every
  pointer position inside the widget.
- **ASK items from submit_check**: see the post-commit check output;
  each is answered here with evidence (verdict + RED/GREEN exits,
  gate table, screenshot hash, no skip, CCN within limits per the
  complexity gate).

## Other findings

- The same unchecked `static_cast<int>(tickAtX(...))` pattern exists
  in `src/gui/noteeditor/NoteCanvasGestures.cpp:111,209`,
  `NoteCanvasInput.cpp:177,424,571,580`,
  `NoteEditorParts.cpp:209,262` - no stepping loop, so no overflow
  there, but the casts are UB for a scroll past INT_MAX. A follow-up
  could route them through a shared clamp in `NoteGrid` (e.g. a
  `tickAtXClamped`); not touched here to keep this unit minimal.
- `NoteGrid::snap` (`NoteGrid.cpp:241-245`) can round INT_MAX up
  past INT_MAX; the lane uses `snapDown` so it is unaffected.
