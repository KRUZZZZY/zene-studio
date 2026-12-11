FIXED

Cluster new-p17-231: a refused oversized shape draw could appear to succeed.

## Verdict evidence (REAL, fixed)

- Pre-fix, `AutomationClip::drawShape` returned `void` and refused silently at
  `src/core/AutomationClipTransforms.cpp` (old line 257): when the wanted point count
  exceeded `DrawShapeMaxPoints` (1<<16) it returned before editing, with no way for a
  caller to tell refusal from success. Its only product caller, the
  `automation.draw_shape` handler in `src/core/ControlCommandsAutomationLanes.cpp`
  (old lines 159-163), called it and then unconditionally returned
  `ControlResult::success(...)`. A draw of 0..200000 by step 1 was therefore
  acknowledged as successful while changing nothing (and while `editableClip` had
  already created an automation track/clip and recorded its undo step).
- Fix at the cause, in `src/core/AutomationClipTransforms.cpp:248-276`:
  `AutomationClip::drawShape` now returns `bool` - `false` when refused whole
  (empty/inverted range or non-positive step at :250, or more than the cap at
  :256-257, in both cases before the range is cleared), `true` when drawn (:275).
  The cap is published as `AutomationClip::DrawShapeMaxPoints` in
  `include/AutomationClip.h:417`, with the new return contract documented at
  `include/AutomationClip.h:419-424`.
- Propagation, in `src/core/ControlCommandsAutomationLanes.cpp:141-187`: the handler
  computes the wanted count from the song ticks before `editableClip` (:163-169) and
  refuses with `InvalidArgs` naming the limit, so a refused draw creates no track/clip
  and records no undo step (the same promise `shapeBoundsFit` already makes at :150).
  It also propagates a `false` from `clip->drawShape(...)` as a failure (:175-185)
  instead of turning it into a success. The point-count arithmetic is
  `(end-start)/step + 2` in both places, the clip origin cancelling in `end-start`.
- No other product caller of `drawShape` exists: a search of `src/` and `include/`
  finds only this command handler (the GUI menu in
  `src/gui/shell/ShellCommandMenus.cpp:131` dispatches the same
  `automation.draw_shape` command, so it inherits the honest refusal). Existing test
  callers in `tests/src/core/AutomationLanesTest.cpp` call it as a statement and are
  unaffected by the now-non-void return.

## Regression test

`AutomationLaneChildrenTest::drawShapeCommandRefusesAnOversizedDraw`
(`tests/src/core/AutomationLaneChildrenTest.cpp:535-554`): an oversized
`automation.draw_shape` (start 0, end 200000, step 1) must be refused with
`InvalidArgs` and must have created no automation clip; a draw inside the limit
(0..192 by 48) must still succeed. Deterministic: fixed tick/step arguments, no
timing, sleeps or races.

Commands and EXIT codes (logs in the run's log folder):

- RED build: `cmake --build build --target AutomationLaneChildrenTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- RED run: `ctest -R AutomationLaneChildrenTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8,
  `FAIL! : AutomationLaneChildrenTest::drawShapeCommandRefusesAnOversizedDraw() '!drawn.ok' returned FALSE` at
  `tests/src/core/AutomationLaneChildrenTest.cpp(545)` - the acknowledgement-as-success bug, seen before any fix.
- GREEN build: `cmake --build build --target AutomationLaneChildrenTest AutomationLanesTest zene -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- GREEN run: `ctest -R "AutomationLaneChildrenTest|AutomationLanesTest" --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` -> EXIT=0
  (2/2 tests passed; the pre-existing direct-API cap test
  `AutomationLanesTest::aDrawThatWouldNameBillionsOfPointsIsRefused` still passes, so
  the cap itself and the inside-limit draw behaviour are unchanged).
- 4b proof: `git diff -- include/AutomationClip.h src/core/AutomationClipTransforms.cpp src/core/ControlCommandsAutomationLanes.cpp > .../logs/fix.patch` -> EXIT=0;
  `git apply -R .../logs/fix.patch` -> EXIT=0; rebuild `AutomationLaneChildrenTest` -> EXIT=0 (`.../logs/build-3.log`);
  run -> EXIT=8 (`.../logs/test-3.log`, test failed); `git apply .../logs/fix.patch` -> EXIT=0;
  rebuild `AutomationLaneChildrenTest AutomationLanesTest zene` -> EXIT=0 (`.../logs/build-4.log`);
  run -> EXIT=0 (`.../logs/test-4.log`). The test therefore fails without the product
  change and passes with it.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0,
  table: PASS fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length; RESULT: PASS.

## Self-check

- "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."
  Yes: RED run EXIT=8 before the fix (test-1.log and, after `git apply -R`, test-3.log);
  GREEN run EXIT=0 with it (test-2.log and test-4.log). Commands above.
- "The test is deterministic: no wall-clock timing, sleeps or races."
  Yes: `drawShapeCommandRefusesAnOversizedDraw` drives the registered
  `automation.draw_shape` command with fixed integer arguments (0..200000 step 1,
  then 0..192 step 48) on a freshly cleared project (`init()` clears the song per
  test slot). No clocks, sleeps, threads or randomness (shape `saw`/`triangle`, no
  `random` seed dependence in the assertions).
- "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."
  Yes: `drawShape` is the cause (silent `void` refusal); it now returns `bool` and the
  sole product caller propagates it. The command additionally pre-checks before
  `editableClip` so a refusal leaves no created track, clip or undo step - matching
  the existing `shapeBoundsFit` refusal contract in the same handler. Siblings in
  `ControlCommandsAutomationLanes.cpp`: `automation.transform` returns the moved
  count from `transformRange` and puts it in its reply (`moved`), and
  `automation.thin` returns the removed count (`removed`), so their refusals are
  already visible to the caller and they insert no points (the cap does not apply);
  `automation.set_curve` returns `NotFound` when the point is absent;
  `automation.lane_add`/`add_trim` never call `drawShape`;
  `automation.last_touched` is read-only; `automation.lanes_set_collapsed` is
  unrelated state. The other automation commands the submit check lists
  (`automation.add_point`, `automation.clear`, `automation.editor_mode`,
  `automation.get_state`, `automation.latency_compensation`,
  `automation.mode_set`, `automation.move_point`, `automation.ramp_get`,
  `automation.ramp_set`, `automation.record_mode_set`) live in other command
  files, never call `drawShape`, and are untouched by this change - their own
  refusals (e.g. the non-finite value checks in `add_point`/`move_point`) were
  already in place and still pass in the same test binary. None needed a change.
- "No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."
  Yes: no saved-data format, member or serialisation changed; the 1<<16 cap is the
  pre-existing cap (same constant value, same `wanted` arithmetic, same refusal
  point before clearing), only its refusal is now reported. Draws inside the limit
  behave byte-for-byte as before (same loop, same tangents, same `dataChanged`),
  verified by `AutomationLanesTest` (EXIT=0) including its inside-limit draw.
  Callers that ignored the return value keep compiling and behaving identically.
- "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: ...". Not applicable: verdict
  is FIXED; the pre-fix behaviour was reproduced by the RED run above.
- Realtime: nothing added runs on the audio thread. `drawShape` and the command
  handler are control/UI-thread edits (they already took `m_clipMutex` and allocated
  QMap nodes before this change); the change adds two integer comparisons, a
  `bool` return and, on the refusal path only, a `QString` error message. No new
  command was added (the command id and schema are unchanged), no undo step is
  recorded for a refusal, and a successful draw is still exactly one undo step via
  the existing `automationClipForEdit` checkpoint/action step. Local TSan does not
  run on this box; the change introduces no shared state (`DrawShapeMaxPoints` is
  `constexpr`), so there is no new race to reason about beyond the pre-existing
  `m_clipMutex` in `drawShape`.
- Portability: no new Qt or stdlib API; `static constexpr long long` and `bool`
  returns are C++20/Qt5-safe. No platform-specific code.

## Files changed

- `include/AutomationClip.h` - `bool drawShape(...)`, published `DrawShapeMaxPoints`, contract doc.
- `src/core/AutomationClipTransforms.cpp` - returns `false`/`true`; cap now the class constant.
- `src/core/ControlCommandsAutomationLanes.cpp` - pre-check before `editableClip`, propagate `false`.
- `tests/src/core/AutomationLaneChildrenTest.cpp` - `drawShapeCommandRefusesAnOversizedDraw`.
- `tests/upstream-modifications.txt` - reasons appended to the existing
  `include/AutomationClip.h` and `src/core/ControlCommandsAutomationLanes.cpp` entries.
  (`src/core/AutomationClipTransforms.cpp` is already in `tests/fork-sources.txt`.)

## Other findings

- None within this finding's scope. For the record only (not changed here):
  `automation.transform` still replies success with `moved: 0` when
  `transformRange` refuses (non-finite inputs or a tick collision); unlike
  `draw_shape` it reports the count in its reply, so the refusal is visible, and
  changing it was outside this finding.
