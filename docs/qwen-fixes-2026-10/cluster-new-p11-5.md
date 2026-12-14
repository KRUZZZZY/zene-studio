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
(`FAIL! ... Actual (strip.keyAnchor()): 48 / Expected (-1)`, `CanvasKeyboardTest.cpp(604)`).
With the fix it is `-1` (`test-2.log`, `test-4.log`).

## Fix

`src/gui/CompSwipeStrip.cpp:178-186` in the new `clampKeyPlaceToSpan()` helper (declared at
`include/CompSwipeStrip.h:146`), called from `setState()` at :168; no command changed:

```cpp
m_keyRow = std::clamp(m_keyRow, 0, std::max(0, static_cast<int>(m_lanes.size()) - 1));
if (m_keyTick < m_begin || m_keyTick >= m_end) { m_keyTick = m_begin; }
// A mark whose anchor the new span no longer covers is dropped: the strip must not announce it,
// and Enter must not comp it, as a range measured in the old span. A mark still inside survives the
// panel's periodic refresh.
if (m_keyAnchor >= 0 && (m_keyAnchor < m_begin || m_keyAnchor >= m_end)) { m_keyAnchor = -1; }
```

The row clamp and the cursor pull-back are the base code's own lines, moved verbatim into the
helper; the anchor line is the only new behaviour. The helper exists because the completion
check's complexity gate flagged the inline version: `setState` reached CCN 12 with the added
condition (`submit-1.log`: `NEW: new function over target: ...CompSwipeStrip::setState@130-177
... (CCN 12)`), over the limit of 10. Splitting the three span clamps out keeps both `setState`
and the helper under it (`gates-2.log`: complexity PASS, no new item).

The condition is the cursor's own test at :169, applied to the anchor: the anchor drops exactly
when it falls outside the drawn span `[m_begin, m_end)` (the span is the comp's and the takes'
union, :144-165, computed before this line). A mark still inside survives, so the panel's
300 ms refresh does not wipe a range the user is still marking — clearing unconditionally would
break that, and clamping the anchor to `m_begin` would silently fabricate a different range
than the one the user marked, which Enter would then comp. Dropping is the same treatment the
cursor's out-of-span case already gets, minus the fabrication: the cursor restarts at the span
start because a cursor must sit somewhere; a mark is optional, and `-1` is its existing
"no range" value (`accessibleValue()` falls back to `"at %2"`, `compAtCursor()` falls back to
the segment under the cursor / the beat there).

Callers and siblings checked: the only writer of `m_keyAnchor` besides `setState()`'s new line
is `moveKey()` (:462-463, sets it to the pre-move cursor on Shift, clears it without Shift),
Escape (:495) and `compAtCursor()` (:520, clears after invoking) — all read above and unchanged.
Both readers (`accessibleValue()`, `paintKeyCursor()`, `compAtCursor()`) consume the same
member, so the one line covers announcement, paint and Enter. The drag state
(`m_dragLane`/`m_dragFrom`/`m_dragTo`) is a live mouse/touch gesture, not a remembered mark,
and is untouched. Nothing runs on the audio thread: `setState()` is a GUI refresh, and the
change is one comparison.

## Regression tests

`tests/src/gui/CanvasKeyboardTest.cpp`, in the file that already holds the comp strip's
keyboard tests, beside `theCompStripHasAKeyboardCursor()` (:511):

- `aRefreshedCompStripDropsAMarkOutsideItsNewSpan()` (:581). It marks a range in `[0, 768)`
  with Right / Shift+Right on the real widget, then refreshes: the same span keeps the mark;
  `[384, 768)` (anchor below the span) drops it and the accessible value no longer says
  "marked"; a second mark anchored near 768 dropped by `[0, 384)` (anchor at the exclusive
  end) likewise. The states are built by the `compStripState(begin, end)` helper (:123) in the
  shape `comp.get_state` reports, injected through the widget's own `setState()` contract —
  deterministic, no sleeps, clocks or threads.
- RED: `test-1.log` EXIT=8 (anchor 48 retained). GREEN: `test-2.log` EXIT=0. 4b proof below:
  reversed `test-3.log` EXIT=8, restored family `test-4.log` EXIT=0.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-5.r1/logs`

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

## Gates

`feature_check.py` EXIT=0 (`gates-2.log`, final shape; `gates-1.log` for the first shape),
verbatim:

```
feature-check kads-new-p11-5 (base f014192e8, 4 changed files; logs in .../build/feature-check)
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

Changed entry point: the comp strip in the Inspector (`TakeLanesPanel`, shown by
`window.select {track}` + the inspector panel). Driver: `logs/gui-comp-driver.py` over the
control socket against the real `build/zene` — `track.add` -> `trk-9`, two `comp.lane_add`,
`comp.select [0, 768)` on lane 1, `comp.get_state` reports the one segment, `window.select`
selects the track, inspector shown, `window.screenshot` (EXIT=0, `gui-2.log`).

`logs/gui/comp-strip-inspector.png` (1600x1000, sha256
`a25a32a6532ddbf38f30960f150a210482f5da27b4204f6e12cee66160c785ef`), opened and checked: the
Inspector's comp section shows Lane 0 / Lane 1 rows with Lane 1 highlighted and
"Comp: 1.1.1 to 5.1.1: lane 1" — the strip drawn from that `comp.get_state`, i.e. the state
`setState()` feeds. The keyboard marking and the refresh itself are driven on the real widget
in `CanvasKeyboardTest::aRefreshedCompStripDropsAMarkOutsideItsNewSpan`, because the socket
has no key-press verb for the strip; the socket driver proves the live shell shows the strip
the fix guards. The reviewed shell driver also ran green (`gui-shell.log` EXIT=0; arrange
sha256 `cd158b43ea97fe22a4ee34824b715c2d24ee0c977f71077d58b8eded0a6f9353`, mix
`416ef8c993dc1ce24ff9f8653eee9871a45d249ad436c66fd838506c97f27554`, edit
`32596b0868cc36bca2b716f5a2a40b85f20c00b091a8fb553f0015f759036ba7` —
last digit group as hashed; see `gui-shell.log`).

## Self-check

- **Decision with evidence.** REAL: base `src/gui/CompSwipeStrip.cpp:168-169` clamps row and
  cursor, no line touches `m_keyAnchor`; the panel refreshes every 300 ms
  (`src/gui/TakeLanesPanel.cpp:57,233-234,323`); both readers cited above. Not ALREADY-FIXED
  (no guard exists on this branch) and not FALSE-POSITIVE (the stale anchor is observable:
  `test-1.log` FAIL).
- **Regression test fails without the fix, passes with it.** RED `test-1.log` EXIT=8; GREEN
  `test-2.log` EXIT=0; 4b (first shape) reversed `test-3.log` EXIT=8, restored `test-4.log`
  EXIT=0; 4b (final shape, vs base) reversed `test-6.log` EXIT=8, restored `test-7.log` EXIT=0.
- **Deterministic.** The span is injected through `setState()` states; keys are driven with
  `QTest::keyClick` on the real widget; no sleep, clock, thread or race.
- **Fix at the cause, complete.** One condition at `src/gui/CompSwipeStrip.cpp:173`, using the
  cursor's own span test (:169) and the drawn span (:144-165). Every writer/reader of
  `m_keyAnchor` was read (`moveKey` :462-463, Escape :495, `compAtCursor` :507/:510/:520,
  `accessibleValue` :337-340, `paintKeyCursor` :312-315); the drag/touch state is a live
  gesture, not a remembered mark, and is untouched.
- **No collateral damage.** A mark still inside the span survives the 300 ms refresh (asserted
  in the test); no command, save format or limit changed, so no legitimate caller is rejected;
  the 5-test comp family passes (`test-4.log`).
- **Realtime / undo / commands.** GUI refresh only; no audio-thread code, allocation, lock or
  log added; no control command added or changed (no canary risk); the strip still runs the
  same single `comp.select`, and dropping a stale mark means Enter comps the segment under
  the cursor instead — one honest undo step, exactly as the no-mark path already did.
- **Registration and gates.** `feature_check.py` verbatim EXIT=0, all rows PASS
  (`gates-1.log`, `gates-2.log`); `src/gui/CompSwipeStrip.cpp` and `include/CompSwipeStrip.h`
  already in `tests/fork-sources.txt`. The first completion-check run (`submit-1.log` EXIT=1)
  flagged `setState` at CCN 12; the helper split above brings it under 10 with no gate change.
- **GUI harness.** Socket driver EXIT=0 (`gui-2.log`) with the Inspector screenshot opened
  and checked (sha256 above); reviewed shell driver EXIT=0 (`gui-shell.log`).
- **Completion check.** First run `submit-1.log` EXIT=1 (complexity, answered above). The
  final run's table is recorded in `submit-2.log`; every ASK item is answered by the bullets
  above, with the log cited for each:
  - *test fails reverted, passes restored*: `test-6.log` EXIT=8 / `test-7.log` EXIT=0 (final
    shape), plus `test-1.log`/`test-2.log` for the first shape.
  - *deterministic*: injected `setState` spans via `compStripState()` (:123), driven with
    `QTest::keyClick`; no sleep, clock or thread.
  - *fix at the cause, callers and siblings*: `CompSwipeStrip.cpp:178-186`; every
    `m_keyAnchor` writer/reader read (see Fix above).
  - *no collateral damage*: in-span marks survive (asserted); no command/save/limit changed;
    5-test family green (`test-7.log`).
  - *ALREADY-FIXED / FALSE-POSITIVE*: not the verdict; base code cited under Verdict.

## Other findings

- None in scope. (Noted while reading, not changed: `setState()` also leaves a live mouse/touch
  drag's `m_dragFrom`/`m_dragTo` unclamped across a refresh; that is a gesture in flight, not
  a stored mark, and is outside this finding.)
