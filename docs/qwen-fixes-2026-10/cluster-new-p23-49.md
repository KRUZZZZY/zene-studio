ALREADY-FIXED

# Cluster new-p23-49: `ControllerConnection::setController()` re-assigned to the controller it already binds

## Verdict and evidence

**ALREADY-FIXED on this branch.** The guard the finding asks for ("return early when `_controller == m_controller`") is in `HEAD` (`34b5e30a2`); it was added by commit `c0893c413a` ("fix(new-p14-73): setting an owned controller to itself no longer frees it", 2026-10-27) before this cluster was dispatched. No product code is changed by this session. A regression test added here proves the guard is what prevents the duplicate `valueChanged()` connection.

Code read this session:

- `src/core/ControllerConnection.cpp:121-127` is the guard, and it returns before every mutation the finding names: `delete m_controller` (`:131`), `removeConnection( this )` (`:137`), `addConnection( this )` (`:152`) and both `QObject::connect` calls (`:153-154` `valueChanged`, `:163-164` `destroyed`). `git blame -L 121,127` attributes every one of those seven lines to `c0893c413a`; `git log -- src/core/ControllerConnection.cpp` lists that commit as the newest one touching the file.
- `src/core/ControllerConnection.cpp:153-154` is the only place the connection wires `valueChanged()`, and it sits after the guard, so a second bind of the same pointer adds nothing.
- The finding's "re-finalized" case: `finalizeConnections()` (`:188-205`) calls `setController()` only for `!c->isFinalized()` connections (`:194`), and `isFinalized()` is `m_controllerId < 0` (`include/ControllerConnection.h:88-91`). The early return sets `m_controllerId = -1` (`:125`), the same value the full path writes at `:148`, so a second finalize pass skips the connection exactly as before.
- The finding's "re-pointed at the same controller" case, user path: `src/gui/AutomatableModelView.cpp:224` calls `m->controllerConnection()->setController( d.chosenController() )`. For a song ("user") controller the dialog hands back the pointer already bound (`src/gui/modals/ControllerConnectionDialog.cpp:324-328`), so pressing OK on an unchanged LFO binding is the path that used to call `removeConnection`/`addConnection` and connect `valueChanged()` a second time. It is a no-op now. (Reachability read from code; not driven through the GUI in this session.)
- Caller audit of every path into `setController( Controller* )`: `src/core/ControllerConnection.cpp:66` (constructor; `m_controller` is `nullptr` there, so the guard cannot fire), `:196` (`finalizeConnections`, guarded by `isFinalized`), `:239` and `:254` (`loadSettings`, a freshly created controller or the song's pointer), `src/gui/AutomatableModelView.cpp:224`, and `src/core/ControlCommandsControllerMap.cpp:144` (constructs a new `ControllerConnection`, never re-points an existing one). The guard covers an identical-pointer call from any of them; the sibling `setController( int )` (`src/core/ControllerConnection.cpp:111-113`) is an empty function and stays untouched.

Why this is not FALSE-POSITIVE: the finding's remedy is present and does exactly what the finding describes. Why it is not FIXED here: this session changed no product line; the guard pre-dates the cluster.

## Regression test

`tests/src/core/MidiLearnTest.cpp:191`, `MidiLearnTest::settingAnUnownedControllerToItselfDoesNotDoubleConnect` (`:191-213`).

- The existing `settingAnOwnedControllerToItselfKeepsIt` (`tests/src/core/MidiLearnTest.cpp:219`, cluster new-p14-73) owns its controller, so with the guard removed it dies on the use-after-free before it can observe a duplicate connection; it cannot pin this symptom.
- The new test uses an LFO, the non-owned, non-Dummy controller type whose `valueChanged()` the connection shares. It counts deliveries: one `Controller::valueChanged()` must produce exactly one `ControllerConnection::valueChanged()`, and the count must stay at one after `setController()` is handed the same pointer. `connectionCount()` and `getController()` are checked too, so the no-op is pinned, not just the signal count.
- Deterministic: the signal is emitted directly on the controller (`Controller::valueChanged` is a public signal; the connect at `:153` is `Qt::DirectConnection`); no timer, clock, render thread, sleep or event loop is involved. The LFO is destroyed by a `QScopedPointer` after the connection's scope, so no `destroyed()` handler fires on a live stack object.
- Without the guard the second emission is delivered twice: `test-red-2.log`, `FAIL!  : MidiLearnTest::settingAnUnownedControllerToItselfDoesNotDoubleConnect() ... Actual (spy.count()): 2, Expected (1): 1`, EXIT 1.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-49.r1/logs`. Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-49`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build with the branch's guard (`HEAD`) | `cmake --build build --target zene MidiLearnTest -j4` | build-1.log | 0 |
| GREEN, before any revert | `cd build/tests && ./MidiLearnTest settingAnUnownedControllerToItselfDoesNotDoubleConnect` | test-green-direct-1.log | 0 (`PASS`, `Totals: 3 passed, 0 failed`) |
| 4b: save the guard hunk | `git show c0893c413a -- src/core/ControllerConnection.cpp > logs/fix.patch` | fix.patch | 0 |
| 4b: check it reverses | `git apply -R --check logs/fix.patch` | - | 0 |
| 4b: revert the guard | `git apply -R logs/fix.patch` | - | 0 |
| 4b: RED build | `cmake --build build --target zene MidiLearnTest -j4` (recompiled `ControllerConnection.cpp`, relinked `zene` and `MidiLearnTest`) | build-red-2.log | 0 |
| **4b: RED** | `cd build/tests && ./MidiLearnTest settingAnUnownedControllerToItselfDoesNotDoubleConnect` | test-red-2.log | **1** (`Actual (spy.count()): 2`, `Expected (1): 1`, `Loc: [../../tests/src/core/MidiLearnTest.cpp(211)]`) |
| 4b: re-apply the guard | `git apply logs/fix.patch` | - | 0 (`git diff --stat` then shows only the test file) |
| 4b: GREEN build | `cmake --build build --target zene MidiLearnTest -j4` | build-green-3.log | 0 |
| **4b: GREEN** | `cd build/tests && ./MidiLearnTest settingAnUnownedControllerToItselfDoesNotDoubleConnect` | test-green-direct-3.log | **0** |
| Family | `cd build/tests && ctest -R '^MidiLearnTest$' --output-on-failure` | test-green-ctest-3.log | 0 (1/1 passed) |
| Family build | `cmake --build build --target MidiLearnThreadTest MidiControllerMenuTest ControllerTemplateMenuTest ControllerConversionTest ControllerFrameNotificationTest AutomationPrepassProofTest -j4` | build-family-4.log | 0 |
| Family run | `cd build/tests && ctest -R '^(MidiLearnTest\|MidiLearnThreadTest\|MidiControllerMenuTest\|ControllerTemplateMenuTest\|ControllerConversionTest\|ControllerFrameNotificationTest\|AutomationPrepassProofTest)$' --output-on-failure` | test-family-5.log | 0 (7/7 passed) |
| Gate | `FEATURE_CHECK_LOG_DIR=<logs>/gate python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gate-feature-1.log | 0 |
| Gate with this report in the tree (2 changed files) | `FEATURE_CHECK_LOG_DIR=<logs>/gate2 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gate-feature-2.log | 0 |

Gate table (`gate-feature-1.log`, base `34b5e30a2`, 1 changed file):

```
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

The gate was run again with this report in the tree (`gate-feature-2.log`, 2 changed files, EXIT 0): the same eight rows PASS.

`fix.patch` is the eight-line guard hunk taken from `c0893c413a`. This session made no product change, so the guard's own commit is the change the RED run reverses: reversing it restores the exact code the finding describes, and the test then fails.

## Self-check

**1. The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Reversing the guard hunk (`git apply -R logs/fix.patch`, EXIT 0), rebuilding (`build-red-2.log`, EXIT 0) and running the test gives EXIT 1: `FAIL!  : ... Actual (spy.count()): 2, Expected (1): 1` (`test-red-2.log`). Re-applying (`git apply logs/fix.patch`, EXIT 0), rebuilding (`build-green-3.log`, EXIT 0) and running it gives EXIT 0 (`test-green-direct-3.log`). The full binary also passes: `ctest -R '^MidiLearnTest$'` EXIT 0 (`test-green-ctest-3.log`). The RED run also confirms the finding's mechanism: the unguarded self-bind made one controller change arrive twice.

**2. The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
It emits `Controller::valueChanged()` directly on the controller, which is a public signal, and counts with `QSignalSpy` through the `Qt::DirectConnection` made at `src/core/ControllerConnection.cpp:153`. No timer, no `qWait`, no audio period, no dispatch of `Controller::dispatchFrameNotifications()` (the control-thread timer needs an event loop, and the test body never spins one). The LFO is created and destroyed inside the test; the connection is destroyed before the controller, so no `destroyed()` handler runs on the stack object.

**3. The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
No product code changed this session; the guard is at the cause (before `delete`, `removeConnection`, `addConnection` and both connects). The callers are audited above (constructor, `finalizeConnections`, both `loadSettings` sites, the GUI dialog path, the controller-map command); none is bypassed, and the guard is a pure identity check, so a different controller takes the unchanged full path. The sibling `setController( int )` (`:111-113`) is empty and was left empty. `m_controllerId = -1` in the early return keeps the post-state identical to the full path (`:148`), which is what `isFinalized()` and the load path read.

**4. No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
Nothing in the product changed: after re-applying, `git diff --stat` lists only `tests/src/core/MidiLearnTest.cpp`. `finalizeConnections()` and `loadSettings()` behave exactly as they did, because the early return is only taken for a non-null argument that is already bound and the full path also resets `m_controllerId`. No limit or check was added. The seven-test controller family passes (`test-family-5.log`, EXIT 0), and the project round-trip test (`BindingSurvivesProjectRoundTrip`) inside `MidiLearnTest` still passes.

**5. If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
`src/core/ControllerConnection.cpp:121-127` — the guard, in `HEAD`; `git blame` and `git log` attribute it to `c0893c413a` (2026-10-27), and the existing regression `tests/src/core/MidiLearnTest.cpp:219` covers the owned-controller half of the same change. The new test at `tests/src/core/MidiLearnTest.cpp:191` proves the duplicate-connection half.

**Realtime.** No product code touched; the test runs on the test thread and neither emits from nor enters the render path. Nothing added allocates, locks, waits or logs on the audio thread.

**Undo and commands.** No undo state and no control command is touched, so the undo-step count and the `ControlCommandsSnapshot` canary are unchanged.

**Portability.** The test uses `QScopedPointer` (Qt 5 and 6), the `SIGNAL()` macro and `QSignalSpy`, which all exist in Qt 5.15; no Qt-6-only API, no `windows.h` name, no `std::filesystem`.

## Other findings

Not fixed here (out of this finding's scope, and each needs its own finding):

- `src/core/Controller.cpp:434-447`: `addConnection`/`removeConnection` only adjust a counter; nothing disconnects the `valueChanged()`/`destroyed()` connections made at `src/core/ControllerConnection.cpp:153-164`. A connection re-pointed A→B (a *different* controller) therefore keeps A's wiring, so A's changes still reach the model and destroying A still calls `deleteConnection()` (`:265-272`) while the connection is bound to B. This is code reading; I did not exercise it.
- `src/core/ControllerConnection.cpp:111-113`: `setController( int )` is an empty function; it stays a no-op because this fix changes no behaviour on that path.
