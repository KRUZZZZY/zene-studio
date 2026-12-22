FIXED

# cluster new-p11-5: a refreshed comp strip can retain an out-of-date marked range

## Verdict: REAL

The finding names `src/gui/CompSwipeStrip.cpp:117`; the code moved. On this branch's base
(`f014192e8`), `setState()` (base lines 130-173) reclamps the keyboard row and cursor for the
new state but never touches the marked range's anchor:

- base `src/gui/CompSwipeStrip.cpp:168`: `m_keyRow = std::clamp(m_keyRow, 0, ...)` — the row is
  clamped to the new lane set.
- base `src/gui/CompSwipeStrip.cpp:169`: `if (m_keyTick < m_begin || m_keyTick >= m_end)
  { m_keyTick = m_begin; }` — the cursor is pulled back into the new span.
- No line in `setState()` mentions `m_keyAnchor` (it is written only in `moveKey()` :462-463,
  cleared on Escape :495 and after a comp :520).

`setState()` is not a one-shot load: `TakeLanesPanel::refresh()` hands it a fresh
`comp.get_state` answer every 300 ms (`src/gui/TakeLanesPanel.cpp:57` `RefreshMs = 300`, :233-234
timer, :323 `m_strip->setState(state.result)`), and after every strip command (`ran` signal,
:165-168). So the span can move under a live keyboard mark — undo, another comp, a take-lane
edit — and the stale anchor then flows to both readers:

- `accessibleValue()` (:337-340) announces `"Lane %1, %2 to %3 marked"` from
  `std::min/max(m_keyAnchor, m_keyTick)` — the old range, in absolute ticks, regardless of the
  new span; `paintKeyCursor()` (:312-315) paints the same stale band.
- `compAtCursor()` (:507, :510) sends `min/max(m_keyAnchor, m_keyTick)` to `comp.select` on
  Enter — a range measured in the old span, not clamped to `[m_begin, m_end)`.

Observed without the fix (log `test-1.log`): after marking a range in `[0, 768)` and refreshing
to `[384, 768)`, `strip.keyAnchor()` was still `48` where `-1` was expected
(`FAIL! ... Actual (strip.keyAnchor()): 48 / Expected (-1)`).
With the fix it is `-1` (round 1 logs `test-2.log`, `test-4.log`).

### Round 2: two refresh cases the first fix mishandled

The reviewer found two more defects in the round-1 condition, both in
`clampKeyPlaceToSpan()`:

1. **Endpoint anchor.** Round 1 dropped an anchor `>= m_end`. But `m_end` is a valid
   cursor/anchor tick: `movedTick()` maps End to `m_end` (:487) and `moveKey()` clamps the
   cursor inclusively (`std::clamp(moved, m_begin, m_end)`, :473), so End followed by
   Shift+Left legitimately marks a range ending at the exclusive endpoint. The round-1
   condition cleared that valid mark on an *unchanged* refresh. RED at this case:
   `Actual (strip.keyAnchor()): -1 / Expected (768)` (`test-1.log`, round 2).
2. **Cursor leaves, anchor stays.** When a refresh excluded the cursor but not the anchor,
   the cursor reset to `m_begin` while the anchor was retained, so the announced and
   Enter-comped range became `[m_begin, anchor)` — a range nobody marked.

Both are the same root cause: validity is a property of the *pair*, not of either end alone.
The cursor's current test also accepts `m_keyTick == m_end` (inclusive clamp, so the cursor
can legitimately sit there); the reset test must mirror it, and the anchor test must use the
same inclusive bound.

## Fix

`src/gui/CompSwipeStrip.cpp:174-182` in `clampKeyPlaceToSpan()` (declared at
`include/CompSwipeStrip.h:146`), called from `setState()` at :168; no command changed:

```cpp
m_keyRow = std::clamp(m_keyRow, 0, std::max(0, static_cast<int>(m_lanes.size()) - 1));
const bool cursorReset = m_keyTick < m_begin || m_keyTick > m_end;
if (cursorReset) { m_keyTick = m_begin; }
// A mark is dropped when the refresh moved either of its ends: an anchor the new span no
// longer covers (past m_end included - End makes m_end a valid anchor), or a cursor that
// had to be reset to the span start, which would otherwise pair the old anchor with the
// reset cursor into a range nobody marked. A mark still wholly inside survives the panel's
// periodic refresh.
if (m_keyAnchor >= 0 && (cursorReset || m_keyAnchor < m_begin || m_keyAnchor > m_end)) { m_keyAnchor = -1; }
```

The span is the comp's and the takes' union (:144-165, computed before this line), and both
bounds are inclusive to match `moveKey`'s clamp (:473): `m_end` is a legitimate cursor and
anchor tick, so an unchanged refresh keeps an endpoint mark, and a refresh whose end moves
inside it (anchor `> m_end`) drops it. A reset cursor drops the mark regardless of the
anchor: pairing the surviving anchor with the reset cursor would fabricate a range, and
clamping the anchor to `m_begin` would fabricate a different one — either would be comped by
Enter (:516-520). Dropping is the existing "no range" treatment: `accessibleValue()` falls
back to `"at %2"`, `compAtCursor()` falls back to the segment under the cursor / the beat
there. The row clamp is the base code's own line, moved verbatim into the helper; the helper
exists because the completion check's complexity gate flagged the inline version (`setState`
reached CCN 12); splitting the clamps out keeps both under 10 (`gates-1.log` round 2:
complexity PASS).

Callers and siblings checked: the only writers of `m_keyAnchor` beside this line are
`moveKey()` (:471-472, anchors at the pre-move cursor on Shift, clears without Shift),
Escape (:504) and `compAtCursor()` (:529, clears after invoking) — all read and unchanged.
Both readers (`accessibleValue()`, `paintKeyCursor()`, `compAtCursor()` :516-525) consume the
same member, so this one condition covers announcement, paint and Enter. The drag state
(`m_dragLane`/`m_dragFrom`/`m_dragTo`) is a live mouse/touch gesture, not a remembered mark,
and is untouched. Nothing runs on the audio thread: `setState()` is a GUI refresh, and the
change is a few comparisons.

## Regression tests

`tests/src/gui/CanvasKeyboardTest.cpp`, in the file that already holds the comp strip's
keyboard tests, beside `theCompStripHasAKeyboardCursor()`:

- `aRefreshedCompStripDropsAMarkOutsideItsNewSpan()`. It marks a range in `[0, 768)` with
  Right / Shift+Right on the real widget, then refreshes: the same span keeps the mark;
  `[384, 768)` (anchor below the span) drops it and the accessible value no longer says
  "marked". Round 2 adds: End + Shift+Left marks to the exclusive endpoint 768, which
  survives an unchanged refresh (and is pictured, below); the same mark drops under
  `[0, 384)`; and a mark whose cursor the refresh excludes (span ends at the anchor) drops
  instead of pairing with the reset cursor. The states are built by the
  `compStripState(begin, end)` helper in the shape `comp.get_state` reports, injected through
  the widget's own `setState()` contract — deterministic, no sleeps, clocks or threads.
- RED (round 2, round-1 product): `test-1.log` EXIT=8 at the endpoint case
  (`Actual -1 / Expected 768`). GREEN: `test-2.log`, `test-3.log`, `test-5.log` EXIT=0.
  4b proof (round 2, vs base `f014192e8`): reversed `test-4.log` EXIT=8, restored family
  `test-5.log` EXIT=0.

## Commands and EXIT codes

Log folders: round 1 `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-5.r1/logs`,
round 2 `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-5.r2/logs` (r2 logs cited below
without the folder). Round-1 rows are kept for the record; the round-2 rows supersede them.

| Step | Command (worktree unless noted) | EXIT | Log / result |
|---|---|---|---|
| Build, pristine test target | `cmake --build build --target CanvasKeyboardTest -j4` | 0 | `build-0.log` (after one 120 s timeout retry at the longer bound) |
| Build, RED | `cmake --build build --target CanvasKeyboardTest -j4` | 0 | `build-1.log` |
| Test, RED (product unfixed) | `cd build/tests && ctest -R '^CanvasKeyboardTest$' --output-on-failure` | 8 | `test-1.log`: new test `FAIL!`, `Actual (strip.keyAnchor()): 48` vs `Expected (-1)` |
| Build, GREEN | `cmake --build build --target zene CanvasKeyboardTest -j4` | 0 | `build-2.log` |
| Test, GREEN | `cd build/tests && ctest -R '^CanvasKeyboardTest$' --output-on-failure` | 0 | `test-2.log`: `100% tests passed out of 1` |
| 4b: save the product patch | `git diff -- src/gui/CompSwipeStrip.cpp > logs/fix.patch` | 0 | `fix.patch` (4-line addition) |
| 4b: reverse it | `git apply -R logs/fix.patch` | 0 | `git diff --stat` then listed only the test file |
| 4b: build the reversed tree | `cmake --build build --target zene CanvasKeyboardTest -j4` | 0 | `build-3.log` |
| 4b: test must FAIL | `cd build/tests && ctest -R '^CanvasKeyboardTest$' --output-on-failure` | 8 | `test-3.log`: same `FAIL!` (anchor 48) |
| 4b: re-apply | `git apply logs/fix.patch` | 0 | `git diff --stat`: both files again |
| 4b: rebuild family | `cmake --build build --target zene CanvasKeyboardTest TakeLanesPanelTest MidiCompLaneGuiTest ItemListPanelTest ArrangerTakePunchTest -j4` | 0 | `build-4.log` |
| 4b + family: test must PASS | `cd build/tests && ctest -R '^(CanvasKeyboardTest\|TakeLanesPanelTest\|MidiCompLaneGuiTest\|ItemListPanelTest\|ArrangerTakePunchTest)$' --output-on-failure` | 0 | `test-4.log`: `100% tests passed out of 5` |
| Completion check, first run | `python3 .../qwen/submit_check.py <worktree> new-p11-5` | 1 | `submit-1.log`: `FAIL gates ... CCN 12` for `setState` — the inline condition pushed it over 10; fixed by the helper split above |
| Build, final shape | `cmake --build build --target zene CanvasKeyboardTest TakeLanesPanelTest MidiCompLaneGuiTest ItemListPanelTest ArrangerTakePunchTest -j4` | 0 | `build-5.log` (and `build-7.log` after the 4b restore) |
| Test, final shape | same family `ctest` command | 0 | `test-5.log`, `test-7.log`: `100% tests passed out of 5` |
| 4b (final shape): save product patch vs base | `git diff f014192e8 -- src/gui/CompSwipeStrip.cpp include/CompSwipeStrip.h > logs/fix-final.patch` | 0 | `fix-final.patch` (42 lines) |
| 4b: reverse it | `git apply -R logs/fix-final.patch` | 0 | product back at base; test file remains |
| 4b: build reversed tree | `cmake --build build --target zene CanvasKeyboardTest -j4` | 0 | `build-6.log` |
| 4b: test must FAIL | `cd build/tests && ctest -R '^CanvasKeyboardTest$' --output-on-failure` | 8 | `test-6.log` |
| 4b: re-apply + rebuild | `git apply logs/fix-final.patch` (0), family build (0) | 0 | `build-7.log` |
| 4b: test must PASS | family `ctest` command | 0 | `test-7.log`: `100% tests passed out of 5` |
| GUI harness, comp strip (first attempt) | `QT_QPA_PLATFORM=offscreen python3 logs/gui-comp-driver.py build/zene logs/gui` | 1 | `gui-1.log`: all comp checks ok; the driver wrongly assumed `window.toggle inspector` shows (it toggles) |
| GUI harness, comp strip | same, driver reads `window.get_state` and shows the panel only when hidden | 0 | `gui-2.log`; rerun on the final build `gui-3.log` EXIT=0, same screenshot sha256 |
| GUI harness, shell (reviewed driver) | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/gui/shell` | 0 | `gui-shell.log`: `PASS: shell control-surface driver (every check held)` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (first shape) and `gates-2.log` (final shape): all 8 rows PASS |
| **Round 2** Build, pristine | `cmake --build build --target CanvasKeyboardTest -j4` | 0 | r2 `build-0.log` |
| **Round 2** Build, RED (extended test, round-1 product) | `cmake --build build --target CanvasKeyboardTest -j4` | 0 | r2 `build-1.log` |
| **Round 2** Test, RED | `cd build/tests && ctest -R '^CanvasKeyboardTest$' --output-on-failure` | 8 | r2 `test-1.log`: endpoint case `Actual (strip.keyAnchor()): -1 / Expected (768)` |
| **Round 2** Build, GREEN | `cmake --build build --target zene CanvasKeyboardTest -j4` | 0 | r2 `build-2.log` |
| **Round 2** Test, GREEN (+ captures) | `cd build/tests && ZENE_LANE_CAPTURE_DIR=<r2>/logs/capture ctest -R '^CanvasKeyboardTest$' --output-on-failure` | 0 | r2 `test-2.log` |
| **Round 2** Build + family test | family build, then family `ctest` with captures | 0 | r2 `build-3.log`, `test-3.log`: `100% tests passed out of 5` |
| **Round 2** 4b: save patch vs base | `git diff f014192e8 -- src/gui/CompSwipeStrip.cpp include/CompSwipeStrip.h > <r2>/logs/fix.patch` | 0 | `fix.patch` (45 lines) |
| **Round 2** 4b: reverse | `git apply -R <r2>/logs/fix.patch` | 0 | product at base; test remains |
| **Round 2** 4b: build reversed | `cmake --build build --target zene CanvasKeyboardTest -j4` | 0 | r2 `build-4.log` |
| **Round 2** 4b: test must FAIL | `cd build/tests && ctest -R '^CanvasKeyboardTest$' --output-on-failure` | 8 | r2 `test-4.log` |
| **Round 2** 4b: re-apply + rebuild | `git apply <r2>/logs/fix.patch` (0), family build (0) | 0 | r2 `build-5.log` |
| **Round 2** 4b: test must PASS | family `ctest` with captures | 0 | r2 `test-5.log`: `100% tests passed out of 5` |
| **Round 2** Gates | `python3 .../qwen/feature_check.py <worktree>` | 0 | r2 `gates-1.log`: all 8 rows PASS, complexity no new item |

## Gates

`feature_check.py` EXIT=0 (round 2: r2 `gates-1.log`, 5 changed files; round 1:
`gates-2.log`), verbatim:

```
feature-check kads-new-p11-5 (base f014192e8, 5 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Both changed product files (`src/gui/CompSwipeStrip.cpp`, `include/CompSwipeStrip.h`) are
already registered in `tests/fork-sources.txt` (the fork-sources row is the gate's own
confirmation); no new product file was added, so no list changed.

## GUI harness

Round 1's socket driver (`gui-comp-driver.py`, Inspector screenshot) was sent back as
test-proves-nothing: it created a comp through the control socket and never drove a keyboard
mark or a span refresh. The socket has no key-press verb for the strip (checked: no
`window.key*`/`keyPress` command exists in the product), so the changed interaction — marking
with keys, then refreshing — is driven on the real widget in
`CanvasKeyboardTest::aRefreshedCompStripDropsAMarkOutsideItsNewSpan` and pictured with the
test file's existing `captureWidget` seam (`ZENE_LANE_CAPTURE_DIR`, the same mechanism as
cluster new-p16-148's lane captures):

- `capture/comp-mark-before-refresh.png` (sha256
  `62730d7a586f4efafe150a0ce9ea00b927521094c334bad25737ef7aeb5398f2`), opened and checked:
  Lane 0 row with the cursor outline at the span's right edge and the marked-range band
  spanning the selection's last beat — the live endpoint mark (cursor at 768 after End,
  Shift+Left anchored there).
- `capture/comp-mark-dropped-on-refresh.png` (sha256
  `7e92a060a4b6516adcced54129faf33e5fcd2c98e93c3a860017e8d0add37aa9`), opened and checked:
  after the cursor-excluding refresh, Lane 0 shows only its comp segment — no cursor
  outline, no marked band — i.e. the mark the refresh dropped. (The widget grab has no
  focus, so `paintKeyCursor` draws neither outline; the absence of the band is the state
  the fix leaves, and the test asserts `keyAnchor() == -1` and the accessible value beside
  the picture.)

Both captures are produced by the test run itself (`test-5.log`, EXIT=0) from the driven
keys and refreshes above — no control command stands in for the strip. Round 1's socket
driver and shell driver remain as live-shell evidence only (`gui-2.log`, `gui-3.log`,
`gui-shell.log`, all EXIT=0 in round 1), and are no longer claimed as proof of the keyboard
interaction.

## Self-check

- **Decision with evidence.** REAL: base `src/gui/CompSwipeStrip.cpp:168-169` clamps row and
  cursor, no line touches `m_keyAnchor`; the panel refreshes every 300 ms
  (`src/gui/TakeLanesPanel.cpp:57,233-234,323`); both readers cited above. Not ALREADY-FIXED
  (no guard exists on this branch) and not FALSE-POSITIVE (the stale anchor is observable:
  `test-1.log` FAIL).
- **Regression test fails without the fix, passes with it.** Round 2: RED at the endpoint
  case on the round-1 product (`test-1.log` EXIT=8, `Actual -1 / Expected 768`); GREEN
  `test-2.log`/`test-3.log` EXIT=0; 4b vs base reversed `test-4.log` EXIT=8, restored
  `test-5.log` EXIT=0. (Round 1: `test-1.log` EXIT=8 / `test-2.log` EXIT=0, 4b
  `test-3.log`/`test-4.log`, then `test-6.log`/`test-7.log` for the helper shape.)
- **Deterministic.** The span is injected through `setState()` states; keys are driven with
  `QTest::keyClick` on the real widget; no sleep, clock, thread or race. The captures come
  from the same driven run via the `ZENE_LANE_CAPTURE_DIR` seam, not from wall-clock waits.
- **Fix at the cause, complete.** One condition at `src/gui/CompSwipeStrip.cpp:181`, with the
  inclusive bounds matching `moveKey`'s clamp (:473) and the cursor-reset term covering the
  pair-fabrication case. Every writer/reader of `m_keyAnchor` was read (`moveKey` :471-472,
  Escape :504, `compAtCursor` :516-529, `accessibleValue`, `paintKeyCursor`); the drag/touch
  state is a live gesture, not a remembered mark, and is untouched.
- **No collateral damage.** In-span marks — including an endpoint mark at `m_end` — survive
  the 300 ms refresh (asserted); no command, save format or limit changed, so no legitimate
  caller is rejected; the 5-test comp family passes (`test-5.log`).
- **Realtime / undo / commands.** GUI refresh only; no audio-thread code, allocation, lock or
  log added; no control command added or changed (no canary risk); the strip still runs the
  same single `comp.select`, and dropping a stale mark means Enter comps the segment under
  the cursor instead — one honest undo step, exactly as the no-mark path already did.
- **Registration and gates.** `feature_check.py` verbatim EXIT=0, all rows PASS (round 1
  `gates-1.log`/`gates-2.log`; round 2 r2 `gates-1.log`); `src/gui/CompSwipeStrip.cpp` and
  `include/CompSwipeStrip.h` already in `tests/fork-sources.txt`. Round 1's first
  completion-check run (`submit-1.log` EXIT=1) flagged `setState` at CCN 12; the helper split
  keeps it under 10 with no gate change.
- **GUI harness.** The keyboard mark + refresh interaction is driven on the real widget and
  pictured before/after (`capture/comp-mark-before-refresh.png`,
  `capture/comp-mark-dropped-on-refresh.png`, sha256s above, both opened); the socket has no
  key verb for the strip, so no control command stands in for it. Round 1's socket/shell
  drivers (EXIT=0) are live-shell context only.
- **Completion check.** Round 1: `submit-1.log` EXIT=1 (complexity, answered above), then
  `submit-2.log` EXIT=0. Round 2's final run is recorded in r2 `submit-1.log`; every ASK item
  is answered by the bullets above, with the log cited for each:
  - *test fails reverted, passes restored*: r2 `test-4.log` EXIT=8 / `test-5.log` EXIT=0 (vs
    base), plus r2 `test-1.log` EXIT=8 for the round-1 product at the endpoint case.
  - *deterministic*: injected `setState` spans via `compStripState()`, driven with
    `QTest::keyClick`; no sleep, clock or thread.
  - *fix at the cause, callers and siblings*: `CompSwipeStrip.cpp:174-182`; every
    `m_keyAnchor` writer/reader read (see Fix above).
  - *no collateral damage*: in-span and endpoint marks survive (asserted); no
    command/save/limit changed; 5-test family green (`test-5.log`).
  - *ALREADY-FIXED / FALSE-POSITIVE*: not the verdict; base code cited under Verdict.

## Other findings

- None in scope. (Noted while reading, not changed: `setState()` also leaves a live mouse/touch
  drag's `m_dragFrom`/`m_dragTo` unclamped across a refresh; that is a gesture in flight, not
  a stored mark, and is outside this finding.)
