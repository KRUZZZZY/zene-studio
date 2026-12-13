FIXED

# cluster new-p16-161 — Failed MIDI learn requests silently disarm the PerformView Learn MIDI button

## Verdict: REAL

In `src/gui/PerformView.cpp` both learn entry points unchecked the Learn MIDI button
*before* calling `session.bind_learn`, regardless of the result:

- `pressScene` (pre-fix): `m_learn->setChecked(false);` then
  `run("session.bind_learn", {action: scene, scene})`.
- `pressStopAll` (pre-fix): the same ordering with `{action: stop_all}`.

`session.bind_learn` refuses when no controller is connected
(`src/core/ControlCommandsLaunchBindings.cpp:350-356`: `bindLearn` returns
`ControlResult::failure(Refused, "no controller is connected (session.bindings_connect)")`
when `LaunchBindings::instance()` is null). So: arm Learn MIDI, press a scene button (or
Stop All) with no controller, the refusal is shown but the button is already disarmed —
the next scene press launches a scene instead of retrying the binding. The pre-existing
test even encoded this: `tests/src/gui/PerformViewTest.cpp` asserted
`!view->learnButton()->isChecked()` after a refused learn.

## The fix

`src/gui/PerformView.cpp:445` (`pressScene`) and `:460` (`pressStopAll`): run
`session.bind_learn` first, and only disarm on success:

```cpp
const ControlResult learning = run(...);
if (learning.ok) { m_learn->setChecked(false); }
```

The notice text is unchanged (`m_notice` = success hint or the refusal message, shown by
`refresh()`), so a refusal is still said, and the armed button now invites the retry.

Siblings checked (fff `bind_learn` / `learnButton` / `setChecked(false)`): the only two
GUI callers of `session.bind_learn` are these two functions. `pressScene` is also reached
by the digit keys (`performKey`, `src/gui/PerformView.cpp:530-534`) and `pressStopAll`
by Escape (`:543`), so both key paths inherit the fix. `launchSelected` (Enter) never
entered the learn path before or after — it is not a learn target, and it leaves the
button armed, which is consistent. No command, schema, undo step, saved data or audio
path is touched; the change is GUI-thread button state only.

## Regression test

`tests/src/gui/PerformViewTest.cpp`:

- `learnMidiBindsTheNextNoteToAScene` (existing, corrected): after a refused learn
  (real `LaunchBindings`, no controller) it now asserts the button **stays checked**
  (`:496`), then connects a controller and presses the scene again *without re-arming* —
  the retry binds the note, and the test now also asserts the button is unchecked after
  the successful request (`:501`). The binding/undo assertions are unchanged.
- `failedLearnKeepsMIDIArmForSceneAndStopAll` (new): injects a refused
  `session.bind_learn` through the test file's existing `CommandHandlerOverride` seam
  (`failedLearn` helper), mouse-clicks scene 2 ("Drop") and Stop All, and asserts both
  times: status shows "no controller", Learn MIDI is still checked, and nothing launched
  (`playingScene(0) == -1`). Then an injected success (`successfulLearn` helper) disarms
  on the scene path (status shows "Drop") and again on the Stop All path ("Stop All").
  Deterministic: the refusal/success are injected handler results — no clock, sleep,
  thread, timer or hardware. With `ZENE_PROOF_SCREENSHOT` set it also captures the window
  through `window.screenshot` (off by default; see GUI evidence).

Test matrix: normal path (existing test: real connect → bind → one undo step), failure
(new test, both paths), exhaustion (no limit exists or is added), reconfiguration
(controller connected after a refusal, retry press binds — existing test), realtime
(nothing on the audio thread; GUI only), platform (`QT_QPA_PLATFORM=offscreen`, the
test's registered environment).

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-161.r1/logs`.
The first build attempt hit the 120 s harness timeout and was rerun with a 2700000 ms
timeout (same log overwritten, EXIT=0).

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target PerformViewTest -j4` (test only, RED) | 0 | `build-1-red.log` |
| 2 | `ctest -R '^PerformViewTest$' --output-on-failure` from `build/tests` — RED | 8 | `test-1-red.log` |
| 3 | `cmake --build build --target zene PerformViewTest -j4` | 0 | `build-2-green.log` |
| 4 | `ctest -R '^PerformViewTest$' --output-on-failure` — GREEN | 0 | `test-2-green.log` |
| 5 | GUI screenshot run (below) | 0 | `screenshot-4.log` |
| 6 | `sha256sum …/perform-learn-failed.png` | 0 | `screenshot-sha.log` |
| 7 | `git diff -- src/gui/PerformView.cpp > …/fix.patch && git apply -R …/fix.patch` | 0 | this report |
| 8 | `cmake --build build --target PerformViewTest -j4` (fix reverted) | 0 | `build-6-proof-red.log` |
| 9 | `ctest -R '^PerformViewTest$' --output-on-failure` — must FAIL | 8 | `test-3-proof-red.log` |
| 10 | `git apply …/fix.patch` | 0 | this report |
| 11 | `cmake --build build --target zene PerformViewTest -j4` | 0 | `build-7-proof-green.log` |
| 12 | `ctest -R '^PerformViewTest$' --output-on-failure` — must PASS | 0 | `test-4-proof-green.log` |
| 13 | `python3 …/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` |
| 14 | from the committed tree (`7769a81254`): `git diff HEAD^ HEAD -- src/gui/PerformView.cpp > …/fix-committed.patch && git apply -R …/fix-committed.patch && cmake --build build --target PerformViewTest -j4` (EXIT=0) then `ctest -R '^PerformViewTest$'` in `build/tests` — the manifest's `red_command` | 8 | `build-8-proof-red.log`, `test-5-proof-red-committed.log` |
| 15 | `git apply …/fix-committed.patch` (EXIT=0), rebuild `zene PerformViewTest`, then the same `ctest` — the manifest's `green_command`; tree clean afterwards | 0 | `build-9-proof-green-committed.log`, `test-6-proof-green-committed.log` |

Row 14's first `ctest` attempt from the worktree root was refused by the lane guard
(EXIT=97, `test-5-proof-red-committed.log` overwritten by the correct rerun from
`build/tests`); `fix-committed.patch` is byte-identical to the pre-commit `fix.patch`
(`diff` EXIT=0, `PATCHES_IDENTICAL`).

RED verbatim (row 9, `test-3-proof-red.log`):

```
FAIL!  : PerformViewTest::learnMidiBindsTheNextNoteToAScene() 'view->learnButton()->isChecked()' returned FALSE. ()
   Loc: [../../tests/src/gui/PerformViewTest.cpp(496)]
FAIL!  : PerformViewTest::failedLearnKeepsMIDIArmForSceneAndStopAll() 'view->learnButton()->isChecked()' returned FALSE. ()
   Loc: [../../tests/src/gui/PerformViewTest.cpp(525)]
Totals: 13 passed, 2 failed, 0 skipped, 0 blacklisted, 3494ms
```

GREEN (rows 4/12): `100% tests passed out of 1`, EXIT=0.

## Gates

`feature_check.py` as installed, unpiped EXIT=0 (`gate-1.log`), 8/8 PASS:

```
feature-check kads-new-p16-161 (base 7c6da9819, 2 changed files; logs in …/build/feature-check)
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

No registration change: no new product file was added — `src/gui/PerformView.cpp` and
`include/PerformView.h` are already in `tests/fork-sources.txt` and
`tests/all-sources.txt`, and `PerformViewTest` is already registered; the gate's
fork-sources / all-sources rows pass on the changed tree.

## GUI evidence (src/gui change)

`ZENE_PROOF_SCREENSHOT=/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-161.r1/logs/perform-learn-failed.png ./PerformViewTest failedLearnKeepsMIDIArmForSceneAndStopAll`
from `build/tests`, EXIT=0 (`screenshot-4.log`). The test drives the real widgets
(`QTest::mouseClick` on the scene button) with an injected refused `session.bind_learn`,
then captures the active PerformView through the control surface's own
`window.screenshot` handler (`window: "active"`). Earlier attempts
(`screenshot-1.log` … `screenshot-3.log`) captured the main window or failed the
active-window check; the final hook hides the main window, re-shows/raises/activates the
view (`requestActivate()` + `qWaitForWindowActive`, asserting
`QApplication::activeWindow() == view`) before invoking it.

I opened the PNG: it is the Perform window — "Playing: nothing", scenes 1 Intro /
2 Drop / 3 Scene 3, STOP ALL — with **Learn MIDI highlighted/armed at top right** and the
status line at the bottom reading `no controller is connected
(session.bindings_connect)`: exactly the post-refusal state the fix keeps (armed, refusal
shown, nothing launched). sha256
`4f4b99cf94cabffff4607d1e9ac28f87c40480f1718903963e94343ab586482b` (`screenshot-sha.log`,
EXIT=0), 48630 bytes.

## Files committed

- `src/gui/PerformView.cpp` — the fix (2 lines moved in each of `pressScene`/`pressStopAll`).
- `tests/src/gui/PerformViewTest.cpp` — corrected assertion, new regression test, screenshot hook.
- `docs/qwen-fixes-2026-10/cluster-new-p16-161.md` — this report.

## Self-check

**? The regression test FAILS without the product change and PASSES with it.**
Rows 7–12 above: `git apply -R fix.patch` EXIT=0, rebuild EXIT=0, ctest EXIT=8 with the
two `FAIL!` rows quoted (both asserting `learnButton()->isChecked()` after a refusal);
`git apply fix.patch` EXIT=0, rebuild EXIT=0, ctest EXIT=0. The initial RED (rows 1–2,
test written before any product edit) was likewise EXIT=8.

**? Deterministic — no wall-clock timing, sleeps or races.**
The new test injects the `session.bind_learn` result through `CommandHandlerOverride`
(the seam the file already uses for read-failure tests): refusal and success are fixed
`ControlResult`s, the clicks are synchronous `QTest::mouseClick`s, and the assertions
read widget/engine state immediately. No `qWait`, timer, thread or hardware MIDI in the
new test. (Pre-existing tests in the file keep their own waits; unchanged.)

**? Fix at the cause, complete, every caller/sibling consistent.**
Cause: unconditional `setChecked(false)` before the command in both learn paths. Fix
applied identically in `pressScene` (`src/gui/PerformView.cpp:445`) and `pressStopAll`
(`:460`), the only two GUI callers of `session.bind_learn` (fff search this session).
Keyboard entry into the same functions (digits → `pressScene`, Escape → `pressStopAll`)
inherits it. Success still disarms on both paths (asserted), the refusal message still
shows (asserted), and a refused press still launches/stops nothing (asserted).

**? No collateral damage.**
No project/save format, config, command id/schema, reversibility row or undo step is
touched — `session.bind_learn` itself is unchanged, so bindings, their undo and old
projects behave exactly as before; only the PerformView button's checked state after a
refusal changes, which is the reported bug. No limit or check was added. Realtime: the
file is GUI-only; nothing new allocates, locks or logs on the audio thread.

**? ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — verdict FIXED (REAL):
pre-fix ordering in `pressScene`/`pressStopAll` (quoted above) plus the RED runs.

**? GUI harness / screenshot for a `src/gui` change.**
Run and inspected this session: command and EXIT=0 in the GUI evidence section,
`screenshot-4.log`, PNG sha256 above. The driver clicks the changed entry point's own
scene button (not the `session.bind_learn` command directly) and the picture shows the
resulting armed state and refusal text.

## Other findings

- `screenshot-1.log` showed `window.screenshot` with `window: "active"` grabbing the main
  window when the PerformView (a `Qt::Window` parented to the main window) had been shown
  but not re-activated under the offscreen platform; `activateWindow()` alone did not make
  it `QApplication::activeWindow()`. Noted for future GUI proof captures; not fixed here
  (outside this finding).
