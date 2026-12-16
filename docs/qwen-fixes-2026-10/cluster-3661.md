FIXED

Cluster 3661: a previous Latch engagement could resume after a mode change
(`src/core/AutomatableModel.cpp`, historically line 981).

## Verdict and evidence

The exact reported sequence — touch in Latch, switch to Read, return to Latch
in the same transport run — was already fixed on this branch by commit
`a9b0608d39` ("fix(automation-modes): a Latch engagement survived a mode
change", whose message names Luna cluster 3661): it clears `m_latchRun` when
leaving Latch, and `testLeavingLatchClearsTheEngagement`
(`tests/src/core/AutomationModesTest.cpp:505-527`) pins it.

Checking the siblings of that fix found the same pattern still present on the
entering side, reproduced this session before the fix:

- `noteAutomationTouchStart()` arms `m_latchRun` unconditionally
  (`src/core/AutomatableModel.cpp:1353`), in any mode.
- The pre-existing clear only ran for `mode != AutomationMode::Latch`, so a
  touch made in Read or Touch, released, then converted by switching to
  Latch in the same run satisfied
  `m_latchRun.load() == transportRun` at `src/core/AutomatableModel.cpp:1397`
  and wrote automation with no touch made in Latch.

Fix (`src/core/AutomatableModel.cpp:1265-1279`): `setAutomationMode()` now
clears `m_latchRun` on any actual mode change (`mode != automationMode()`),
which covers both leaving Latch (the reported path, unchanged behaviour) and
entering Latch. Re-setting the mode already in force is not a change and
keeps a live engagement, as before. Regression test
`testEnteringLatchRequiresAFreshTouch`
(`tests/src/core/AutomationModesTest.cpp:533-550`) covers the Read and Touch
origins in the same run and the fresh-touch re-arm for each.

Callers/siblings checked: every mode change funnels through
`setAutomationMode()` — the GUI menu invokes `automation.mode_set`
(`src/gui/AutomationModeMenu.cpp:65-68`), whose handler calls
`setAutomationMode(mode)` (`src/core/ControlCommandsAutomation.cpp:204`);
the mixer-route restore calls it too
(`src/core/ControlCommandsMixerRoutes.cpp:328`). The only store to
`m_automationMode` is `src/core/AutomatableModel.cpp:1278`. No command was
added or changed.

Test matrix: normal path (fresh touch in Latch re-arms, both tests);
failure path (Latch→Read→Latch and Read/Touch→Latch in the same run do not
write); reconfiguration paths (any non-Latch detour and any entry into Latch
clear; redundant same-mode set preserves — by the `mode != automationMode()`
condition at `src/core/AutomatableModel.cpp:1274`); audio-thread constraints
(one relaxed atomic load added on the GUI-thread setter, no allocation,
lock, wait or log anywhere; `automationWantsWrite()` remains a pure relaxed
load/store decision); platform (existing `AutomationModesTest` target only,
no new file, no Qt-6-only API).

## Commands run (unpiped, logs in the 3661.r1 log folder)

Baseline on the untouched branch (reported path already fixed):

- `cmake --build build --target zene AutomationModesTest -j4` EXIT=0 (build-1.log)
- `ctest -R '^AutomationModesTest$' --output-on-failure` (from build/tests) EXIT=0 (test-1.log)
- Temporarily removed the a9b0608d39 clearing block:
  `git diff -- src/core/AutomatableModel.cpp > .../logs/revert-existing-fix.patch` EXIT=0;
  rebuild EXIT=0 (build-2.log);
  `ctest -R '^AutomationModesTest$' --output-on-failure` EXIT=8 (test-2.log) —
  sole failure `testLeavingLatchClearsTheEngagement` at
  `tests/src/core/AutomationModesTest.cpp:520`
- `git apply -R .../logs/revert-existing-fix.patch` EXIT=0; rebuild EXIT=0
  (build-3.log); ctest EXIT=0 (test-3.log)

Sibling tests attempted on the restored tree (environment-limited, see
Self-check): build EXIT=0 (build-4.log); ctest EXIT=8 (test-4.log) —
`ControlAutomationModesTest`/`AutomationModeMenuTest` fail because this
build has no built instrument modules (`LMMS_TEST_PLUGIN_DIR`), as their own
messages state.

New regression test, RED before the product change:

- `cmake --build build --target zene AutomationModesTest -j4` EXIT=0 (build-5.log)
- `ctest -R '^AutomationModesTest$' --output-on-failure` EXIT=8 (test-5.log) —
  sole failure `testEnteringLatchRequiresAFreshTouch` at
  `tests/src/core/AutomationModesTest.cpp:544`; the pre-existing leaving
  test passed, confirming the reported path was already fixed

GREEN and the 4b reverse/reapply proof:

- After the fix: build EXIT=0 (build-6.log); ctest EXIT=0 (test-6.log)
- `git diff -- src/core/AutomatableModel.cpp > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-7.log);
  ctest EXIT=8 (test-7.log) — sole failure the new entering test
- `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-8.log);
  ctest EXIT=0 (test-8.log)

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3661`
  EXIT=0 (feature-check-2.log): all gates PASS, including complexity and
  file-length (no new item). Registration unchanged: both files were already
  registered (`src/core/AutomatableModel.cpp` in
  `tests/upstream-modifications.txt:873`; the test file in
  `tests/CMakeLists.txt:117`).

## Self-check

- Regression test FAILS with the product change reverted and PASSES with it:
  reversing only `src/core/AutomatableModel.cpp` (`git apply -R fix.patch`)
  gives ctest EXIT=8 with the sole failure
  `testEnteringLatchRequiresAFreshTouch` (test-7.log); reapplying gives
  EXIT=0 (test-8.log). The pre-existing reported path was likewise proved
  sensitive: removing the a9b0608d39 block gives EXIT=8
  (`testLeavingLatchClearsTheEngagement`, test-2.log), restoring EXIT=0
  (test-3.log).
- Deterministic, no wall-clock/sleeps/races: the new test injects
  `t0 = 1000000` and `run = 7` into
  `noteAutomationTouchStart(t0, run)` / `automationWantsWrite(run, t0)`
  (`tests/src/core/AutomationModesTest.cpp:535-548`); timestamps are values,
  not clocks.
- Fix at the cause and complete: the cause is stale `m_latchRun` surviving a
  mode change; the clear now happens in the single funnel
  `setAutomationMode()` (`src/core/AutomatableModel.cpp:1274-1278`) for every
  caller listed above (GUI menu → `automation.mode_set` handler, mixer-route
  restore, direct test callers). The only other writers of the latch state
  are the touch arming (`:1353`) and the transport-run token, both covered
  by the existing tests in the same family (all 24 slots pass, test-8.log).
- No collateral damage: no product behaviour changes except that a mode
  change disarms the latch; mode, trim and run-token state are runtime-only
  (not persisted — `docs/AUTOMATION-MODES.md` §4 item 2), so old projects
  load and render exactly as before, and the full `AutomationModesTest`
  family still passes. The wider sibling binaries
  (`ControlAutomationModesTest`, `AutomationModeMenuTest`) could not run in
  this build: their own output says the built instrument modules are absent
  (`LMMS_TEST_PLUGIN_DIR`), a pre-existing environment limit unrelated to
  this diff (test-4.log); unverified here, not claimed.
- ALREADY-FIXED portion: the reported Latch→Read→Latch sequence was already
  fixed on this branch (commit a9b0608d39; clear at the pre-existing
  `mode != AutomationMode::Latch` branch, now subsumed by
  `src/core/AutomatableModel.cpp:1274`), proved by test-2/test-3 above. The
  verdict is FIXED because the entering-Latch sibling was still live and is
  closed by this commit.
- Realtime/undo/commands: the change is one relaxed atomic load and (on an
  actual mode change) one relaxed atomic store on the GUI thread in
  `setAutomationMode()`; nothing runs on the audio thread, nothing allocates
  or locks, no signal is emitted, no undo step or control command is added
  (mode changes remain unjournalled runtime state, as documented).
- Portability: plain C++20/Qt-agnostic code in an existing function; no new
  API, headers, files or platform calls, so Qt 5.15/MSVC/macOS are
  unaffected beyond the existing target.
