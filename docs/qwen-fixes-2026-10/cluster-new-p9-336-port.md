FIXED

# Cluster new-p9-336-port — closing one Phase Scope can silence a newly opened one

## Verdict: REAL, ported and fixed

Accepted commits on `bugs/qwen-new-p9-336` (`045319f40f`, `177abab6ec`, `68142210a2`) were ported onto this
branch's train base (`050/m0-train-83`, which contains `050/m0-train-79`). `MixerMeteringTest.cpp` was resolved as a
union rather than by choosing a side: the target's includes (`<atomic>`, `<thread>`, tooltip helpers, feed-latch
helpers, PeakIndicator/tooltip tests, `QScopeGuard` `stopProcessing` changes and fader-drag tests) are all kept, and
the port adds `<QDir>`, `<QFileInfo>`, `<QPointer>`, `showsSignal()`, `reopenedScopeShotPath()`,
`aClosedPhaseScopeLeavesTheOneOpenedAfterItAlone()` and
`theReopenedPhaseScopeIsCapturedAfterTheClosedOneIsGone()`. There is exactly one closing brace for the anonymous
namespace, and `PhaseScopeView.cpp`'s fix applies cleanly (identical diff to `045319f40f`).

The finding points at the window's destructor. In `src/gui/PhaseScopeView.cpp:158-165` it read:

```cpp
PhaseScopeWindow::~PhaseScopeWindow()
{
	PhaseScopeTap::instance().setChannel(PhaseScopeTap::Off);  // nothing left to look at
}
```

`showPhaseScope()` (`src/gui/PhaseScopeView.cpp:229-244`) builds a second window whenever `openPhaseScope()`
(`:219-227`) finds none visible, because a window closed with `Qt::WA_DeleteOnClose` is only hidden until its
deferred delete runs. The destructor turned the one shared tap off, silencing the newly opened window until its next
40 ms poll reset the picture and `frames_seen`.

## Fix

`src/gui/PhaseScopeView.cpp` only (no header changed):

- `:65-68` file-local `PhaseScopeWindow* g_tapOwner` — the GUI-thread window that last pointed the tap.
- `:184-185` `setChannel()` takes ownership in the same statement that points the tap.
- `:160-164` `~PhaseScopeWindow()` lets go only while it still owns the tap; otherwise it leaves the open window's
  tap alone.
- `:200-201` a hidden window's poll no longer takes the tap back from the window opened after it.

No audio-thread code changed; `PhaseScopeTap::push()`/`latest()`/`written()` are untouched. No control commands were
added. Both changed files are already registered fork sources (`tests/fork-sources.txt`).

## Regression tests and test matrix

Tests in `tests/src/gui/MixerMeteringTest.cpp`:

- `aClosedPhaseScopeLeavesTheOneOpenedAfterItAlone()` (`:1148-1190`) — normal open/close/reopen path, hidden-window
  poll path, reverse-direction second round, and teardown (tap `Off`). Deterministic: it delivers the deferred delete
  with `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` and reads GUI-thread tap state; no
  wall-clock timing or races.
- `theReopenedPhaseScopeIsCapturedAfterTheClosedOneIsGone()` (`:1194-1228`) — drives the same close/reopen/deferred
  delete walk and photographs the reopened window with the control socket's `window.screenshot`, checking the reply
  matches the dialog's size.
- Helpers `showsSignal()` (`:274-281`) and `reopenedScopeShotPath()` (`:284-287`).

Test matrix covered: normal reopen before deferred delete (`:1150-1168`), hidden-window poll and re-show
(`:1169-1177`), second round in the other direction (`:1178-1187`), final teardown (`:1188-1190`), audio-thread path
unchanged (GUI-only change), supported platforms (only `QPointer`, `QDir`, `QFileInfo`, `QEvent`,
`QCoreApplication::sendPostedEvents`, all present in Qt 5.15 and Qt 6).

## Commands run (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-336-port.r3/logs/`)

| Run | Command | Exit | Result |
|---|---|---:|---|
| GREEN build | `cmake --build build --target MixerMeteringTest zene -- -j4 > .../logs/build-1.log 2>&1` | 0 | Built test and `zene` with fix. |
| GREEN | `cd build/tests && ctest -R "^MixerMeteringTest$" --output-on-failure > .../logs/test-1.log 2>&1` | 0 | 1/1 passed. |
| PATCH save/reverse | `git diff -- src/gui/PhaseScopeView.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | Product file reversed; test kept. |
| RED build | `cmake --build build --target MixerMeteringTest -- -j4 > .../logs/build-2-red.log 2>&1` | 0 | Built without the product fix. |
| RED | `cd build/tests && ctest -R "^MixerMeteringTest$" --output-on-failure > .../logs/test-2-red.log 2>&1` | 8 | `43 passed, 2 failed`: both new slots fail, `Actual (PhaseScopeTap::instance().channel()): -1`, `Expected (0)`, at `MixerMeteringTest.cpp(1167)` and `(1207)`. |
| PATCH restore | `git apply .../logs/fix.patch` | 0 | Product fix restored. |
| GREEN build | `cmake --build build --target MixerMeteringTest zene -- -j4 > .../logs/build-3-green.log 2>&1` | 0 | Rebuilt with fix. |
| GREEN | `cd build/tests && ctest -R "^MixerMeteringTest$" --output-on-failure > .../logs/test-3-green.log 2>&1` | 0 | 1/1 passed (`MixerMeteringTest`). |
| SIBLING build | `cmake --build build --target PhaseScopeTapTest -- -j4 > .../logs/build-4-family.log 2>&1` | 0 | Built tap sibling test. |
| SIBLING family | `cd build/tests && ctest -R "^(MixerMeteringTest\|PhaseScopeTapTest)$" --output-on-failure > .../logs/test-4-family.log 2>&1` | 0 | 2/2 passed (`PhaseScopeTapTest`, `MixerMeteringTest`). |
| GUI harness | `cd build/tests && ctest -R "^ControlMixingRouting$" --output-on-failure > .../logs/gui-harness-1.log 2>&1` | 0 | 1/1 passed (`ControlMixingRouting`). |
| GATES | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-336-port > .../logs/gates-1.log 2>&1` | 0 | `RESULT: PASS`, 8/8 rows. |

## Screenshot evidence

`theReopenedPhaseScopeIsCapturedAfterTheClosedOneIsGone()` writes
`build/tests/phase-scope-reopened.png` through `window.screenshot` after closing the first Phase Scope, reopening it
before the deferred delete, and delivering the delete. Copied to
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-336-port.r3/logs/phase-scope-reopened.png`, sha256
`b4db4dcb32d6bba0b31eb377b9991ecf7c867b4d634162bc4e0dc29a9871567e`. I opened it: it shows the reopened Phase Scope
on `Channel: Master`, the goniometer's upright mono line, `Correlation 1.00  (+1 mono, 0 wide, -1 out of phase)`
and the correlation bar — the second window, still live after the first one's destructor ran.

## Self-check

- Verdict and evidence: REAL, fixed in `src/gui/PhaseScopeView.cpp:65-68,160-164,184-185,200-201`, with RED proof
  above (`logs/test-2-red.log`, ctest EXIT=8: both new slots fail, `Actual -1 / Expected 0` at
  `MixerMeteringTest.cpp(1167)` and `(1207)`) and GREEN proof (`logs/test-3-green.log`, ctest EXIT=0: 1/1 passed;
  `logs/test-4-family.log`, EXIT=0: 2/2 passed). The fix patch is `logs/fix.patch`; its reverse/apply/rebuild/run
  sequence is recorded in the table above.
- Determinism: the regression test delivers the queued delete explicitly with
  `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` at
  `tests/src/gui/MixerMeteringTest.cpp:1165`, verifies the destructor ran via `QPointer::isNull()` at `:1166`, and
  reads the GUI-thread `PhaseScopeTap::instance().channel()` directly. It uses no sleep, wall clock or timer race
  (the 40 ms poll is invoked directly by `refresh()`). The capture slot's bounded wait only waits for the visual
  test tone; the fix is decided by the deterministic regression slot.
- Cause complete, callers and siblings: every place the shared tap is moved is covered — `setChannel()` takes
  ownership (`:184-185`), `~PhaseScopeWindow()` releases only if still owner (`:162-164`), and `refresh()` only
  calls `setChannel()` while visible (`:200-201`). The open-window lookup `openPhaseScope()` already ignores hidden
  windows. No other caller changes the tap except the untouched audio `PhaseScopeTap::push()`; `PhaseScopeTapTest`
  passes in the sibling family run.
- No collateral damage: no header, persistence format, limit or validation changed; only `PhaseScopeView.cpp`
  (GUI ownership) and the test file changed. Other Phase Scope behaviour (minimised windows remain `isVisible()`,
  last window teardown sets `Off`) is unchanged and asserted in the test.
- Not ALREADY-FIXED/FALSE-POSITIVE: the finding was real; RED run reproduced `-1` where `0` was expected before the
  product fix.
- Port/union resolution: `MixerMeteringTest.cpp` keeps target includes/helpers/tests (`<atomic>`, `<thread>`,
  tooltip helpers, feed-latch helpers, PeakIndicator/tooltip tests, `QScopeGuard` `stopProcessing` changes,
  fader-drag tests) and adds `<QDir>`, `<QFileInfo>`, `<QPointer>`, `showsSignal()`, `reopenedScopeShotPath()`, the
  regression slot and the capture slot; one anonymous-namespace closing brace at `:289`. All old and new test slots
  compile and pass together (`logs/test-3-green.log`).
- Gate table: `RESULT: PASS`, 8/8 rows, `EXIT=0` (`logs/gates-1.log`).
- Clean tree, commit and completion check: `submit_check.py` result `PASS - submit`, `EXIT=0`
  (`logs/submit-check-2.log`).

## Other findings

None.
