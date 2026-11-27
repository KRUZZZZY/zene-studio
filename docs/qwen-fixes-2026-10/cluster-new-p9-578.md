FIXED

# Cluster new-p9-578 - Keyboard point movement can overflow the tick

## Verdict

**FIXED.** The finding is real: at the last tick a `TimePos` holds, the automation editor's arrow keys added a
grid step to the point's tick in `int`, which is signed overflow (undefined behaviour) and moved the point to a
different tick - in the run below, to tick 0, the start of the project. The step is now added in `int64` and the
sum clamped to the ticks a `TimePos` holds, so a step past the last tick edits nothing (as a step past tick 0
already edited nothing), while a step back still moves the point.

## Evidence (file:line)

The finding cites `AutomationEditorKeys.cpp:155`, and on this branch's base (`3436a808b6`) that is exactly the
buggy line:

- base `src/gui/editors/AutomationEditorKeys.cpp:151` - `void AutomationEditor::moveKeyPoint(int ticks, float value)`
- base `src/gui/editors/AutomationEditorKeys.cpp:155` - `const int to = std::max(0, tick + ticks);` (signed `int`
  addition with no overflow check; only the low end was clamped)
- `include/LmmsTypes.h:35` - `using tick_t = std::int32_t;` so a tick is 32-bit and `INT_MAX` is the last tick
  a `TimePos` can hold.
- the step is small but non-zero: `AutomationEditorKeys.cpp:132` passes
  `sign * AutomationClip::quantization() * (coarse ? 4 : 1)`; `AutomationClip::quantization()` is
  `DefaultTicksPerBar / Quantizations[i]` (`AutomationEditor.cpp:1887`) with `Quantizations` =
  `{1, 2, 4, 8, 16, 32, 64, 3, 6, 12, 24, 48, 96, 192}` (`include/Editor.h:36-38`), so the step is 1..768 ticks
  and `INT_MAX + step` wraps for every possible step.

A point at that tick is reachable user data, not a hypothetical:

- `src/core/ControlVocabulary.cpp:117-119` - `tickProperty()` is `integerProperty(0, 0x7fffffff)`, so the command
  surface accepts `automation.add_point` / `automation.move_point` at song tick 2147483647 (clip at tick 0 ->
  clip-local `INT_MAX`).
- `src/core/AutomationClip.cpp:1309` - `loadSettings` reads `<time pos="...">` with
  `element.attribute("pos").toInt()` and stores it with no range check, so a saved project with a point near
  `INT_MAX` loads exactly as written.
- `src/core/AutomationClip.cpp:423` - `putValue` clamps only the low end (`std::max(TimePos(0), newTime)`), and
  `AutomationClip.cpp:394` sizes the clip from the last node, so such a point is a legal time-map key.

Observed without the fix (this session): pressing Right on the point at `INT_MAX` moved it to tick 0 -
`test-8-red-single.log`: `Actual (ticksOf(clip)): 0`, `Expected ((QList<int>{marker, last})): 96`.

## The change

`src/gui/editors/AutomationEditorKeys.cpp` (`moveKeyPoint`), one expression and its includes:

```
- const int to = std::max(0, tick + ticks);
+ const auto moved = static_cast<std::int64_t>(tick) + ticks;
+ const int to = static_cast<int>(std::clamp<std::int64_t>(moved, 0, std::numeric_limits<tick_t>::max()));
```

plus `#include <cstdint>` and `#include <limits>`. Now at `src/gui/editors/AutomationEditorKeys.cpp:161-162`.

Why clamp rather than refuse: the function already had the low-end clamp and an early return that makes an
edit at an end a no-op with no undo step (`if (to == tick && toValue == from) { return; }`, now the line after
the clamp). Clamping to the tick type's own maximum gives the top end the same honest behaviour - the key does
nothing - instead of a spoken refusal for a key press that is legitimate but cannot move anything. It rejects
no destination that was representable before: `INT_MAX` was and is a valid key, and every sum that did not
overflow is unchanged.

Undo: no new journal step. At the top end the early return runs before `automationedit::movePoint`, so no
checkpoint is taken; a real move still goes through `movePoint` (command or in-place, one step each), which the
test exercises with one `control.undo`.

## Test matrix (procedure step 3)

The regression target and its dependencies exist: `tests/src/gui/AutomationEditorEditingTest.cpp` is registered
in `tests/CMakeLists.txt` (line 1386, CTest #490, `QT_QPA_PLATFORM=offscreen`) and the target builds. No
prerequisite was missing; the one environment gap (no instrument plugin module built) was closed by building
`tripleoscillator`, not by changing the test.

| path | how it is covered |
|---|---|
| normal | existing `aControlTheSurfaceCannotNameMovesToo` and `arrowKeysMoveAPointThroughTheCommand` (the latter now drives a real instrument through `automation.move_point`), plus the new test's step Back and one `control.undo` |
| failure | the new test's Right and Shift+Right at the last tick: the edit must not happen and the point must not move (no wrong tick, no undo step) |
| exhaustion | the point sits at `std::numeric_limits<int>::max()`, the extreme of the tick domain - the exact case the `int` addition wrapped on |
| reconfiguration | no configuration surface; the clip's grid step is read from `AutomationClip::quantization()` and asserted `> 0`, so the test cannot silently stop exercising the addition |
| audio thread | untouched: `moveKeyPoint` runs only from `AutomationEditor::keyPressEvent` on the GUI thread; no allocation, lock, wait, I/O or signal was added |
| platforms | standard C++20 only (`std::clamp`, `std::int64_t`, `std::numeric_limits`) with the already-present `<algorithm>`; no Qt-6-only API; the test uses `QTest::keyClick` as the file already did |

The test sets up its clip directly (a time map is only data), then drives the real widget:
`QTest::keyClick(editor, Qt::Key_Left, Qt::ControlModifier)` chooses the point, `QTest::keyClick(editor,
Qt::Key_Right)` and `(..., Qt::ShiftModifier)` move it, and the time map is read back. No timing, sleep,
thread or wall clock is involved.

Test: `tests/src/gui/AutomationEditorEditingTest.cpp:182`
`aPointAtTheLastTickDoesNotWrapWhenMovedRight`. The clip holds a marker point at tick 96 and the point under
test at `INT_MAX` (tick 0 left free, so a wrapped destination is a different, observable tick); the test ends
by restoring the clip the editor had before it, because the next test in the file drives that clip.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-578.r1/logs`. Every command ran from the
worktree root or `build/tests`; builds at `-j4`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target AutomationEditorEditingTest -j4` (baseline) | `build-1-test-target.log` | 0 |
| 2 | `ctest -R AutomationEditorEditingTest --output-on-failure` (untouched tree) | `test-2-baseline.log` - `6 passed, 1 failed` | 8 |
| 3 | RED: same build, new test added, product untouched | `build-2-red.log` | 0 |
| 4 | `ctest -R AutomationEditorEditingTest` - new test fails | `test-3-red.log` - `6 passed, 2 failed`; `FAIL ... aPointAtTheLastTickDoesNotWrapWhenMovedRight() Actual (ticksOf(clip)): 0, Expected: 96` | 8 |
| 5 | fix applied; `cmake --build build --target AutomationEditorEditingTest -j4` | `build-3-green.log` | 0 |
| 6 | `ctest -R AutomationEditorEditingTest` - new test passes, but it left its clip open and the next test failed | `test-4-green.log` (`theItemListEditsTheAutomationPoints` `Actual: 72, Expected: 0`) | 8 |
| 7 | test isolation fixed (restore the editor's clip); build | `build-4-green.log` | 0 |
| 8 | `ctest -R AutomationEditorEditingTest` - only the pre-existing plugin failure left | `test-5-green.log` - `7 passed, 1 failed` | 8 |
| 9 | 4b: `git diff -- src/gui/editors/AutomationEditorKeys.cpp > logs/fix.patch` | `fix.patch` | 0 |
| 10 | 4b: `git apply -R .../logs/fix.patch` | `4b-exits.log` `REVERSE_APPLY_EXIT=0` | 0 |
| 11 | 4b: `cmake --build build --target AutomationEditorEditingTest -j4` | `build-7-red-single.log` | 0 |
| 12 | 4b: `./AutomationEditorEditingTest aPointAtTheLastTickDoesNotWrapWhenMovedRight` | `test-8-red-single.log` - `2 passed, 1 failed`, `Actual (ticksOf(clip)): 0`, `Expected: 96`, loc `:205` | 1 |
| 13 | 4b: `git apply .../logs/fix.patch` | `4b-exits.log` `REAPPLY_EXIT=0` | 0 |
| 14 | 4b: `cmake --build build --target AutomationEditorEditingTest -j4` | `build-8-green-single.log` | 0 |
| 15 | 4b: `./AutomationEditorEditingTest aPointAtTheLastTickDoesNotWrapWhenMovedRight` | `test-9-green-single.log` - `3 passed, 0 failed` | 0 |
| 16 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature_check.log` - 8 rows PASS, `RESULT: PASS` | 0 |
| 17 | `cmake --build build --target AutomationLaneChildGuiTest -j4` (the other GUI test that drives these keys) | `build-9-sibling.log` | 0 |
| 18 | `ctest -R AutomationLaneChildGuiTest --output-on-failure` | `test-10-sibling.log` - `1/1 Passed` | 0 |
| 19 | `cmake --build build --target zene -j4` (relink the app against the fixed library) | `build-10-zene.log` | 0 |
| 20 | `cmake --build build --target tripleoscillator -j4` (the test fixture instrument) | `build-11-plugin.log` | 0 |
| 21 | `ctest -R AutomationEditorEditingTest --output-on-failure` | `test-11-family-full.log` - `1/1 Passed`, `100% tests passed` | 0 |
| 22 | `python3 logs/screenshot-driver.py build/zene logs/016-window-screenshot.png` | `screenshot-run.log` - `{'height': 1000, 'width': 1600}`, `sha256=ceba43ebd7c685b756e663f5e4632ec06795f4c286303432f44b85ff2ef39c2d` | 0 |

Steps 2, 4, 6 and 8 are the trail this fix went through; 21 is the family's final state, fully green.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Rows 9-15: `git apply -R` of `logs/fix.patch` (product hunk only, EXIT 0), rebuild EXIT 0, test EXIT 1 with
   `Actual (ticksOf(clip)): 0` / `Expected: 96` (`test-8-red-single.log`); `git apply` back (EXIT 0), rebuild
   EXIT 0, test EXIT 0 with `3 passed, 0 failed` (`test-9-green-single.log`). The same round trip at `ctest`
   level is rows 3-4 (EXIT 8) and 15/21 (EXIT 0).

2. **The test is deterministic.**
   No wall clock, sleep, timer or thread. It injects the state the finding describes (a point whose tick is
   `std::numeric_limits<int>::max()`, set through `AutomationClip::putValue`), injects key events with
   `QTest::keyClick`, and asserts on the time map read back with `ticksOf()`. The only seam is the real widget
   the user presses.

3. **The fix is at the cause and complete; every caller and sibling checked.**
   - `moveKeyPoint`'s only caller is `moveByArrow` (`AutomationEditorKeys.cpp:126`, called at `:123` from
     `editPointByKey`), whose
     Left/Right branch passes the grid step and whose Up/Down branch passes `0`; all four call shapes go
     through the fixed clamp.
   - The step itself cannot overflow: `sign * quantization() * (coarse ? 4 : 1)` with `quantization()` in
     1..192 is at most 768 ticks (`include/Editor.h:36-38`), so no wider type is needed there.
   - The destination the clamp produces flows into `automationedit::movePoint(..., int toTick, ...)`
     (`AutomationEditorKeys.cpp:167`), which clamps the low end again and hands `TimePos(toTick)` to
     `putValue`/the command - a `tick_t` (`std::int32_t`) range value, which the clamp guarantees.
   - The other entry into the same edit, `ItemListAutomationSource.cpp:88-101`, moves a point by a tick typed
     into a cell (`toTick = value - origin()`, line 95) - a different arithmetic that never adds a step - and
     is unchanged; its test `theItemListEditsTheAutomationPoints` passes (row 21).
   - `automationedit::movePoint` / `moveInPlace` / `moveByCommand` are unchanged; the command path is exercised
     green by `arrowKeysMoveAPointThroughTheCommand` (row 21, with `tripleoscillator` built) and the in-place
     path by `aControlTheSurfaceCannotNameMovesToo` and the new test.
   - Declarations unchanged (no header edited), so no other target needed rebuilding beyond the library and
     `zene` (row 19).

4. **No collateral damage.**
   `git diff` shows one product file, `src/gui/editors/AutomationEditorKeys.cpp` - nothing on the save, load or
   render paths, so old projects load exactly as before. The upper bound is the tick type's own maximum, so no
   destination that was representable before is now refused, and in-range sums behave identically (the old
   `std::max(0, ...)` is `std::clamp(..., 0, max)` for them). The change can only turn a wrapped tick into the
   point staying where it was. Family and sibling GUI tests: rows 21 and 18, both EXIT 0.

5. **Verdict ALREADY-FIXED / FALSE-POSITIVE:** not applicable, the verdict is FIXED.

## Completion check

| # | command | log | EXIT |
|---|---|---|---|
| 23 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-578` | `submit-check-2-final.log` - 5 PASS, 0 FAIL, `RESULT: PASS - submit` | 0 |
| 24 | `git apply --check -R logs/fix.patch` (the patch matches the committed tree) | `patch-check.log` - `PATCH_MATCHES_COMMITTED_TREE_EXIT=0` | 0 |
| 25 | `python3 <5039 lane>/logs/validate-proof.py logs/proof.json <worktree>` (the proof manifest's key sets, commit and screenshot sha256) | `validate-proof-final.log` - `RESULT: PASS` | 0 |

`logs/proof.json` names commit `0f2b0e72ed141270ea32e8fd11798cef1fafef07` (the docs-citation correction on top of
`fa783e337ecb004dd64852fe259186f03e5a7c4b`, which holds the product code), the regression test with its red and
green exits, and the screenshot with its sha256.

## Other findings

1. **Pre-existing environment failure, now closed.** Before any change, `arrowKeysMoveAPointThroughTheCommand`
   failed with `'!m_track.isEmpty()' returned FALSE. (no instrument to drive (LMMS_TEST_PLUGIN_DIR))`
   (`test-2-baseline.log`), because no instrument plugin module was built in this build tree. Building
   `tripleoscillator` (row 20) made the whole family pass (row 21). No test was weakened or skipped.
2. **`src/gui/editors/AutomationPointEdit.cpp:60`** - `origin + tick` and `origin + toTick` are the same class
   of unchecked `int` addition on ticks, on the way into `automation.move_point`. Not changed here: it only
   forms the song tick a nameable control's command is called with, and the state where it can overflow is a
   point already sitting beyond the last song tick (only reachable from a loaded project, since `loadSettings`
   does not validate `pos`). In that state the command's own `ticks = songTicks - origin`
   (`ControlCommandsAutomationTools.cpp:164`) also lands outside the time map, so the move is refused rather
   than misapplied: a refusal, not the wrong tick this finding describes, and a change there would only alter
   an error message. It cannot be covered by a test in this environment without a nameable parameter
   (instrument/effect plugin) whose song tick exceeds `INT_MAX`; worth its own finding.
3. **`src/gui/editors/ItemListAutomationSource.cpp:95`** - `toTick = value - origin()` subtracts the clip origin
   from a cell value in `int`; a cell value near `INT_MAX` on a clip with a negative origin would overflow the
   same way. Different surface, different arithmetic, not this finding.
4. **`src/core/AutomationClip.cpp:1309`** - `loadSettings` accepts any `<time pos>` up to `INT_MAX` with no range
   check; the fix stops that data from being *moved to a wrong tick*, but a project may still hold a point at
   the very last tick. Left as it is (behaviour outside the bug).
5. Cosmetic: a clip whose last point is at `INT_MAX` makes `ClipView`/`AutomationClipView` ask for a huge size,
   so Qt logs `QWidget::setMinimumSize: ... The largest allowed size is (16777215,16777215)` (`QWARN`, not a
   failure).
