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
  12-tick step timed out at 120 s waiting for it to finish).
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
`aStrokeInTheControllerLaneIsOneEdit`, line 1286): sets
`gridTicks = 100000000`, scrolls the grid to tick 2,000,000,000 at
1 px/tick, presses the controller lane at x=1, moves to the point
snapping to 2,100,000,000, then to a point whose raw tick is past
INT_MAX (the feeder clamp), grabs the lane (paintStroke), releases,
and asserts exactly the two points `{2000000000, 2100000000}` were
committed, then undoes. The huge step is deliberate: with the
original 12-tick plan the unfixed wrapped loop sweeps ~4 billion
ticks (first RED attempt: `timeout 120`, EXIT=124, no failure line),
while the wide step makes the unfixed code wrap to a few dozen
bogus negative points and fail fast - the same boundary, no hang.
Saturation at INT_MAX itself is exercised by the third move
(`past`): fixed code clamps to INT_MAX, snaps down to
2,100,000,000, and adds no new points. The lane picture mid-stroke
is saved to `$ZENE_EVIDENCE_PNG`
(`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-87.r1/logs/lane-stroke.png`,
sha256 `1a6de1d09666aa16927fc7d818c55e84eab9f36c74dd29efc528d5902ca40449`):
the "Mod wheel (CC 1), 0 to 127" lane with the stroke band painted
across the full width and no wrapped garbage.

No new control command; no audio-thread code touched (GUI thread
only); undo stays one step (asserted in the test). Existing tests
unchanged and passing, including `aStrokeInTheControllerLaneIsOneEdit`
(exactly 5 points for ticks 0..48).

## Commands and EXIT codes (all output in the log folder)

| step | command | EXIT |
|---|---|---|
| RED build (first) | `cmake --build build --target NoteEditorTest -j4 > .../logs/build-1.log 2>&1` | 2 (test compile error: QCOMPARE nested in QVERIFY2 - fixed in the test) |
| RED build | same, `build-2.log` | 0 |
| RED run (12-tick plan) | `cd build/tests && timeout 120 ./NoteEditorTest aStrokeAtTheLastTicksOfTheClipStaysInRange > .../logs/test-red-1.log 2>&1` | 124 (unfixed loop sweeping ~4B ticks; test restructured to the wide step) |
| RED run | same, `test-red-2.log` | 1 - `clip.controllers_set refused: a point needs tick >= 0`, `'mod != nullptr' returned FALSE` (1340) |
| GREEN build | `cmake --build build --target NoteEditorTest LaneReadoutTest -j4 > .../logs/build-4.log 2>&1` | 0 |
| GREEN run | same test, `test-green-1.log` | 0 - `PASS : aStrokeAtTheLastTicksOfTheClipStaysInRange()`, Totals 3 passed |
| family | `cd build/tests && ctest -R "^(NoteEditorTest|LaneReadoutTest)$" --output-on-failure > .../logs/test-family-1.log 2>&1` | 0 (NoteEditorTest and LaneReadoutTest both Passed) |
| 4b revert | `git diff -- src/gui/noteeditor/ControllerLaneView.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b rebuild (no fix) | `cmake --build build --target NoteEditorTest -j4 > .../logs/build-redproof.log 2>&1` | 0 |
| 4b RED | same test, `test-redproof.log` | 1 - same FAIL at (1340) |
| 4b reapply | `git apply .../logs/fix.patch` | 0 |
| 4b rebuild + GREEN | `build-greenproof.log`, `test-greenproof.log` | 0, GREEN_EXIT=0 - PASS |
| family again | `test-family-2.log` | 0 |
| app build | `cmake --build build --target zene -j4 > .../logs/build-zene.log 2>&1` | 0 |
| gates | `python3 .../feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1` | 0 - all 8 gates PASS |
| evidence capture | `ZENE_EVIDENCE_PNG=.../lane-stroke.png ./NoteEditorTest aStrokeAtTheLastTicksOfTheClipStaysInRange` (`test-evidence.log`) | 0 |
| final family | `test-family-final.log` | 0 |
| final gates | `feature-check-final.log` | 0 |

## Self-check

- **ASK: the regression test FAILS with the product change reverted
  and PASSES with it (exit codes).** Yes: with the fix reverted
  (`git apply -R logs/fix.patch`, rebuild exit 0) the test exits 1
  (`test-redproof.log`: `clip.controllers_set refused: a point needs
  tick >= 0`, `'mod != nullptr' returned FALSE` at
  `NoteEditorTest.cpp:1340`); with the fix reapplied (rebuild exit 0)
  it exits 0 (`test-greenproof.log`: PASS, Totals 3 passed). The
  earlier independent RED/GREEN pair (`test-red-2.log` exit 1,
  `test-green-1.log` exit 0) shows the same.
- **ASK: the test is deterministic: no wall-clock timing, sleeps or
  races (name the seam or injected values).** Yes: no `QTest::qWait`,
  no timers, no sleeps. It injects exact pixel positions through
  `QTest::mousePress`/`mouseMove`/`mouseRelease` on the lane widget
  itself, with the grid step (100000000), scroll (2000000000) and
  pixels-per-tick (1.0) set explicitly, so every snapped tick is
  computed, not raced. The wide step is the seam that keeps the
  unfixed wrap from sweeping ~4 billion ticks (observed: the
  12-tick version timed out at 120 s, `test-red-1.log`), making the
  failure fast and identical on every run.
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
- **GUI evidence**: `lane-stroke.png` (sha256 above) shows the
  changed entry point driven mid-stroke - the user gesture (mouse
  press/move on the lane widget) and the painted stroke band.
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
