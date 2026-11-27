FIXED

# Cluster new-p9-579 — Converting a clip-local tick to a song tick can overflow

Finding: `src/gui/editors/AutomationPointEdit.cpp:59` (Luna patrol, "BUG 6").

## Verdict and evidence

**REAL, FIXED.** The code on this branch (HEAD `3436a808b6`) computed both sums in plain `int`, unchecked:

```
$ git show HEAD:src/gui/editors/AutomationPointEdit.cpp | sed -n '53,63p' | nl -ba -v53
    57  	const int origin = clip->startPosition().getTicks();
    58  	const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("automation.move_point"),
    59  		{{QStringLiteral("track"), address.target}, {QStringLiteral("parameter"), address.parameter.id()},
    60  			{QStringLiteral("ticks"), origin + tick}, {QStringLiteral("new_ticks"), origin + toTick},
    61  			{QStringLiteral("new_value"), static_cast<double>(model->scaledValue(toValue))}});
```

`origin` is a `tick_t` and `tick`/`toTick` are clip-local ticks; `tick_t` is `std::int32_t`
(`include/LmmsTypes.h:35`), so `origin + tick` and `origin + toTick` are signed `int` additions that can leave the
type — undefined behaviour — and the wrapped value is what the command received.

What that did, and why it is reachable:

- `automation.move_point` validates its arguments before the handler (`ControlRegistry.cpp:251`) and both tick
  arguments use `tickProperty()`, which is `integerProperty(0, 0x7fffffff)`
  (`src/core/ControlVocabulary.cpp:117-120`). A sum above `INT_MAX` wraps into `[INT_MIN, -2]`, so the command
  refused it and the key press did nothing, with a nonsense error. The RED run below shows exactly that:
  `new_ticks: -2.14748e+09 is below the minimum 0`.
- Points live in the clip's time map keyed by **clip-local** ticks, and `automation.add_point` writes its `ticks`
  argument straight into that map as a local tick (`src/core/ControlCommandsAutomationEdit.cpp:92-93`), with the
  schema allowing up to `INT_MAX`. A clip that starts anywhere but 0 can therefore hold a point whose song tick
  does not fit the type.
- The automation editor's keys move a point a grid step from its **local** tick with no upper bound
  (`AutomationEditor::moveKeyPoint`, `const int to = std::max(0, tick + ticks)`,
  `src/gui/editors/AutomationEditorKeys.cpp:152-160`), and its item list converts a typed song tick back to local
  with `value - origin()` (`src/gui/editors/ItemListAutomationSource.cpp:96`). Both call
  `automationedit::movePoint`.

So the overflow is reachable through the product's own commands (`automation.add_point` near the end of the tick
type, then a key press or an item-list edit on that point), not only through a hand-edited project.

## The fix

- **`src/gui/editors/AutomationPointEdit.cpp:54-69`** — new file-local `songTicksOf`: both sums in
  `std::int64_t`, and `false` when either leaves `int`'s range. The conversion now happens in exactly one place.
- **`src/gui/editors/AutomationPointEdit.cpp:71-83`** — `moveByCommand` takes the checked song ticks instead of
  the clip and a local tick, so no unchecked sum is left in it.
- **`src/gui/editors/AutomationPointEdit.cpp:130-134`** — `movePoint` asks for the command only when the control is
  addressable **and** the song ticks fit; otherwise it takes the in-place path the function already uses for "no
  command can name this control": `clip->addJournalCheckPoint()`, remove, insert — one undo step, clip-local all
  along.

For every move whose sums fit, the ticks handed to `automation.move_point` are identical to before, so behaviour
outside the bug does not change. For a move that could not be expressed before (a silent refusal), the point now
moves instead — the same result the in-place path already gives a clip whose control has no address.

Siblings checked:

- `src/gui/editors/ItemListAutomationSource.cpp:96/131` — the **reverse** conversion, song → local
  (`toTick = value - origin()`). Both operands are non-negative (clip starts are clamped at 0 by
  `Clip::movePosition`, `src/core/Clip.cpp:284-286`; the typed value is clamped at 0) and
  `origin + toTick == value <= INT_MAX`, so this direction cannot overflow. Left unchanged.
- `src/gui/editors/AutomationEditorKeys.cpp:154` — `tick + ticks` is a **clip-local** addition (a local tick plus
  `quantization()*4`), not a song-tick conversion. Not this finding; see Other findings.
- No other local→song conversion in the GUI editors touches an automation point (`AutomationPointEdit.cpp:57` was
  the only one; `ItemListAutomationSource.cpp:131` is the reverse direction).
- The handler's own 32-bit subtraction (`ticks = songTicks - origin`, `src/core/ControlCommandsAutomationTools.cpp:157-166`)
  is a different file and a different cluster; listed under Other findings, not changed here.

## Regression test

`tests/src/core/AutomationLaneChildrenTest.cpp:412-462`, slot
`movePointKeepsAMoveWhoseSongTickDoesNotFitTheTickType`. It sits next to new-p16-294's direct `movePoint` tests for
the same function, in the file that already drives it at function level; both GUI callers funnel into this one
function, so both are covered.

Setup: an automation clip on a new automation track for the test's instrument parameter (its start at
`INT_MAX - 1000`), auto-resize off, length 960 (its own end `INT_MAX - 40` still fits, so only the point
conversion is at issue), one point at local tick 864.

| matrix row | what the slot drives |
| --- | --- |
| normal path | `movePoint(864, 960)`: both song ticks fit → still through `automation.move_point`; the point is at 960. |
| failure, destination sum | `movePoint(960, 1056)`: `origin + 1056 = INT_MAX + 56` → must move in place, point at 1056. |
| failure, source sum | `movePoint(1056, 96)`: the **source's** song tick is the one that does not fit → moves in place, point at 96. |
| exhaustion / boundary | the two moves above are the exact boundary; the clip's own geometry stays inside the type. |
| reconfiguration | none applies (no settings, no state machine on this path). |
| undo | one `control.undo` puts the point back at 1056 — the in-place move is one honest step. |
| audio thread | `movePoint` is GUI-thread only (the automation editor's keys and item list); `songTicksOf` is pure arithmetic; nothing added allocates, locks, waits or logs on any render path. |
| platforms | `<cstdint>` and `<limits>` only; no new API, nothing Qt-version specific (Qt 5 / MSVC / GCC). |

Deterministic: no wall-clock, sleeps or races. Every tick in the test is explicit.

## Commands and exit codes

`W` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-579`,
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-579.r1/logs`. Builds use `CCACHE_DISABLE=1`
(the shared ccache temp dir is not writable from this lane); the compiler is unchanged.

| Step | Command (from `W` unless noted) | Result |
| --- | --- | --- |
| RED build (test, unfixed) | `CCACHE_DISABLE=1 cmake --build build --target AutomationLaneChildrenTest -j4 > LOGS/build-red-1.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| RED run (unfixed) | `cd build/tests && ctest -R '^AutomationLaneChildrenTest$' --output-on-failure > LOGS/test-red-1.log 2>&1` | ctest reports `0% tests passed, 1 tests failed out of 1`; `FAIL!  : …::movePointKeepsAMoveWhoseSongTickDoesNotFitTheTickType() '…(clip, 960, 1056, value, &error)' returned FALSE. (new_ticks: -2.14748e+09 is below the minimum 0)` at `AutomationLaneChildrenTest.cpp(447)` (this run's numeric exit was not written into the log; the same unfixed tree's exit is `8` in the 4b row below) |
| GREEN build | `CCACHE_DISABLE=1 cmake --build build --target zene AutomationLaneChildrenTest -j4 > LOGS/build-green-1.log 2>&1; echo EXIT=$?` | `EXIT=0` (`Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/editors/AutomationPointEdit.cpp.o`, `Linking CXX executable ../zene`, `Linking CXX executable AutomationLaneChildrenTest`) |
| GREEN run | `cd build/tests && ctest -V -R '^AutomationLaneChildrenTest$' > LOGS/test-green-2.log 2>&1; echo EXIT=$?` | `EXIT=0`; `PASS … ::movePointKeepsAMoveWhoseSongTickDoesNotFitTheTickType()`, `Totals: 15 passed, 0 failed`, `100% tests passed out of 1` |
| 4b save fix | `git diff -- src/gui/editors/AutomationPointEdit.cpp > LOGS/fix.patch` | `DIFF_EXIT=0` (63 lines) |
| 4b reverse fix | `git apply -R LOGS/fix.patch` | `REVERT_EXIT=0` |
| 4b unfixed build | `CCACHE_DISABLE=1 cmake --build build --target zene AutomationLaneChildrenTest -j4 > LOGS/build-4b-unfixed-1.log 2>&1; echo BUILD_EXIT=$?` | `BUILD_EXIT=0` (recompiles `AutomationPointEdit.cpp.o`) |
| 4b unfixed run | `cd build/tests && ctest -V -R '^AutomationLaneChildrenTest$' --output-on-failure > LOGS/test-4b-unfixed-1.log 2>&1; code=$?; echo CTEST_EXIT=$code >> LOGS/test-4b-unfixed-1.log; exit $code` | `CTEST_EXIT=8`; `14 passed, 1 failed`; same `FAIL!` line and message |
| 4b re-apply fix | `git apply LOGS/fix.patch` | `APPLY_EXIT=0` |
| 4b fixed build | `CCACHE_DISABLE=1 cmake --build build --target zene AutomationLaneChildrenTest -j4 > LOGS/build-4b-fixed-1.log 2>&1; echo BUILD_EXIT=$?` | `BUILD_EXIT=0` (recompiles `AutomationPointEdit.cpp.o`) |
| 4b fixed run | `cd build/tests && ctest -V -R '^AutomationLaneChildrenTest$' --output-on-failure > LOGS/test-4b-fixed-1.log 2>&1; code=$?; echo CTEST_EXIT=$code >> LOGS/test-4b-fixed-1.log; exit $code` | `CTEST_EXIT=0`; `PASS …`, `Totals: 15 passed, 0 failed` |
| family build | `CCACHE_DISABLE=1 cmake --build build --target AutomationEditorEditingTest AutomationLaneChildGuiTest AutomationLanesTest AutomationModeMenuTest AutomationClipDisconnectTest -j4 > LOGS/build-family-1.log 2>&1; echo BUILD_EXIT=$?` | `BUILD_EXIT=0` |
| family run | `cd build/tests && ctest -R '^(AutomationLaneChildrenTest\|AutomationEditorEditingTest\|AutomationLaneChildGuiTest\|AutomationLanesTest\|AutomationModeMenuTest\|AutomationClipDisconnectTest)$' --output-on-failure > LOGS/test-family-1.log 2>&1; code=$?; echo CTEST_EXIT=$code >> LOGS/test-family-1.log; exit $code` | `CTEST_EXIT=0`; `6/6` passed (`100% tests passed out of 6`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py W > LOGS/gates-1.log 2>&1; echo GATES_EXIT=$? >> LOGS/gates-1.log` | `GATES_EXIT=0`, `RESULT: PASS` (table below) |
| GUI screenshot | `cd W/tests && QT_QPA_PLATFORM=offscreen python3 LOGS/gui_shot.py W LOGS/shots > LOGS/gui-shot-1.log 2>&1; echo SHOT_EXIT=$?` | `SHOT_EXIT=0`; real `zene` over the control socket, `window.screenshot` → `LOGS/shots/automation-point-arrange.png`, 1600x1000, sha256 `1e202057097a2e78a83c39dd9cb89117ba112da08fe88699c14a616270538da2` |

Gate table (`LOGS/gates-1.log`):

```
feature-check kads-new-p9-579 (base 3436a808b, 2 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATES_EXIT=0
```

## Files committed

- `src/gui/editors/AutomationPointEdit.cpp`
- `tests/src/core/AutomationLaneChildrenTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p9-579.md`

No new files, so neither `tests/fork-sources.txt` (both edited files are already registered there, lines 2467 and
2746) nor `tests/upstream-modifications.txt` changes. No control command added, so the ControlCommandsSnapshot
canary is untouched. No header changed, so only the one translation unit and its targets were rebuilt.

## Self-check

Each ASK item of `submit_check.py` is answered below, in the checker's order.

- **ASK: the regression test fails with the product change reverted and passes with it (exit codes).**
  `git apply -R LOGS/fix.patch` → rebuild → `ctest -V -R '^AutomationLaneChildrenTest$'` → **`CTEST_EXIT=8`**
  (`14 passed, 1 failed`; `FAIL!` on the new slot, `LOGS/test-4b-unfixed-1.log`); `git apply LOGS/fix.patch` →
  rebuild → same ctest → **`CTEST_EXIT=0`** (`15 passed, 0 failed`, `LOGS/test-4b-fixed-1.log`). Both builds
  recompiled `AutomationPointEdit.cpp.o` (`sed -n '/AutomationPointEdit/p'` on both build logs), so the difference
  is not a stale binary. The first, pre-4b RED run (`LOGS/test-red-1.log`) shows the same failure and message.
- **ASK: the test is deterministic (name the seam or injected values it uses).** The seam is the exported
  function itself: `gui::automationedit::movePoint(clip, tick, toTick, value, error)` is called directly, with every
  tick injected as a literal — clip start `INT_MAX - 1000` (2147482647), clip length 960, auto-resize off, point at
  local 864, then the moves 864→960 (both sums fit), 960→1056 (`INT_MAX + 56`) and 1056→96 (source sum
  `INT_MAX + 56`). No timer, event loop, sleep, thread or wall clock is involved, and no value is derived from the
  machine; the undo assertion drives the same journal synchronously through `control.undo`.
- **ASK: the fix is at the cause and complete.** The unchecked sums existed once, in `moveByCommand`; the
  conversion is now `songTicksOf` (`src/gui/editors/AutomationPointEdit.cpp:54-69`), the only local→song conversion
  on this path, and both of its results are checked. The test drives the destination sum and the source sum
  separately. Callers/siblings checked: both GUI callers of `movePoint` (`AutomationEditorKeys.cpp:152-160`,
  `ItemListAutomationSource.cpp:88-105`) compute only clip-local ticks, so they gain no unchecked sum; the reverse
  conversion in the item list (`value - origin()`) cannot overflow for non-negative clip starts and a value clamped
  at 0, and is untouched; the wider type the value flows into is the command's `tickProperty()` (0..INT_MAX), which
  the checked ticks always satisfy. The remaining 32-bit arithmetic found on related paths is listed under Other
  findings, in other files and clusters, and not changed here.
- **ASK: no collateral damage.** For every move whose sums fit, the integers passed to `automation.move_point` are
  identical to before (the added check only gates the pair), so no other caller's behaviour changes; the new branch
  only takes over a case that was refused outright before, so no saved data, project file or command reply changes
  for any move that already worked, and no limit was added that could reject a legitimate caller. The in-place path
  is the one the function already uses for a control no command can name, with its own journal checkpoint.
- **ASK: ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED (the pre-fix code and the
  RED log show the defect, and the fix is in the same commit).
- **Undo, realtime, commands.** One `control.undo` reverts the in-place move (asserted in the slot); nothing on a
  render path changed (`movePoint` is GUI-thread only, `songTicksOf` is arithmetic); no command was added, so the
  ControlCommandsSnapshot canary does not move.
- **Registration and gates.** Both edited files are already listed in `tests/fork-sources.txt`; the gate table above
  is `RESULT: PASS` with exit 0, including complexity (no new item — `songTicksOf` is CCN 5) and file length.

## Other findings

- `src/gui/editors/AutomationEditorKeys.cpp:154` — `const int to = std::max(0, tick + ticks)` adds a grid step to
  the chosen point's **local** tick in `int`. A point already at local `INT_MAX` (reachable through
  `automation.add_point`, whose `ticks` schema allows it) makes a Right/Shift+Right overflow before `movePoint` is
  reached. Same bug class, different file and line; not changed here.
- `src/core/ControlCommandsAutomationTools.cpp:157-166` — the handler converts its song-tick arguments back to
  local ticks with 32-bit `songTicks - origin` / `toSong - origin`. A script that passes a valid song tick against a
  clip whose start is large can overflow there. Different cluster; flagged, not fixed.
- `src/core/Clip.cpp` — `endPosition()`/`changeLength` add a clip's start to its length in `int`, so a clip that
  starts within its own length of `INT_MAX` overflows. The regression test keeps its clip's end inside the type on
  purpose (auto-resize off, length 960) so it exercises only the point conversion. Flagged, not fixed.
